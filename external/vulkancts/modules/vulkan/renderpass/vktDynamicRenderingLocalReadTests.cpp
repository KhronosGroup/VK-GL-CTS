/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2023 The Khronos Group Inc.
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
 * \brief Vulkan Dynamic Rendering Local Read Tests
 *//*--------------------------------------------------------------------*/

#include "deRandom.hpp"
#include "deUniquePtr.hpp"

#include "tcuImageCompare.hpp"
#include "tcuRGBA.hpp"
#include "tcuTestLog.hpp"
#include "tcuTextureUtil.hpp"
#include "tcuVectorUtil.hpp"
#include "tcuStringTemplate.hpp"

#include "vkBarrierUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkPipelineConstructionUtil.hpp"
#include "vktDynamicRenderingLocalReadTests.hpp"
#include "vktDynamicRenderingSuspendResumeTestsUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkRefUtil.hpp"
#include "vktTestGroupUtil.hpp"
#include "vktTestCase.hpp"
#include "vkTypeUtil.hpp"

#include <iostream>
#include <algorithm>
#include <sstream>
#include <utility>
#include <numeric>
#include <cstring>

namespace vkt::renderpass
{
namespace
{

using namespace vk;

constexpr uint32_t kMaxLocation = 3u;

enum class TestType
{
    // Test maximum number of attachments(color + depth + stencil) readback as input
    MAX_INPUT_ATTACHMENTS = 0,

    // Test maximum attachments remapped repeatedly
    MAX_ATTACHMENTS_REMAPPED_REPEATEDLY,

    // Use input attachments without explicitly setting up any mappings
    INPUT_ATTACHMENTS_WITHOUT_MAPPING,

    // Test that color attachment locations set to ATTACHMENT_UNUSED are not written, and that writes to unmapped locations are discarded
    UNUSED_WRITEN_DISCARDED,

    // Test mapping depth + stencil to no index
    DEPTH_STENCIL_MAPPING_TO_NO_INDEX,

    // Test mapping depth + stencil to no index and DS attachment having only the depth aspect.
    // The test clears depth and reads from it in the shader.
    DEPTH_STENCIL_MAPPING_TO_NO_INDEX_DEPTH_CLEAR,

    // Test mapping depth + stencil to no index and DS attachment having only the stencil aspect.
    // The test clears stencil and reads from it in the shader.
    DEPTH_STENCIL_MAPPING_TO_NO_INDEX_STENCIL_CLEAR,

    // Test mapping depth + stencil to the same index
    DEPTH_STENCIL_MAPPING_TO_SAME_INDEX,

    // Test mapping depth + stencil to large index
    DEPTH_STENCIL_MAPPING_TO_LARGE_INDEX,

    // Test mapping depth + stencil so only one takes an index, the other does not
    DEPTH_MAPPING_STENCIL_NOT,

    // Test that blend state is using unmapped indexes
    MAPPING_NOT_AFFECTING_BLEND_STATE,

    // Test interaction with VK_EXT_color_write_enable
    INTERACTION_WITH_COLOR_WRITE_ENABLE,

    // Test interaction with VK_EXT_graphics_pipeline_library
    INTERACTION_WITH_GRAPHICS_PIPELINE_LIBRARY,

    // Test interaction with VK_EXT_extended_dynamic_state3
    INTERACTION_WITH_EXTENDED_DYNAMIC_STATE3,

    // Test interaction with VK_EXT_shader_object
    INTERACTION_WITH_SHADER_OBJECT,

    // Test remapping a single attachment.
    REMAP_SINGLE_ATTACHMENT_MONOLITHIC,
    REMAP_SINGLE_ATTACHMENT_FAST_LIB,
    REMAP_SINGLE_ATTACHMENT_SHADER_OBJECT,

    // One subpass input attachment, where that input is also the color attachment
    FEEDBACK_LOOP,

    // One subpass input attachment, where that input is also the color attachment,
    // With VK_EXT_shader_object
    FEEDBACK_LOOP_ESO,

    // One subpass input attachment, where that input is also the color attachment,
    // MSAA variant
    FEEDBACK_LOOP_MSAA,

    // Only a color attachment is exported from the fragment shader
    FRAG_SHADER_ONLY_COLOR,

    // Test maximum remapped attachments with gap that uses read pipeline only
    MAX_REMAPPED_ATTACHMENTS_WITH_GAP_READ_ONLY,

    // Test maximum remapped attachments with gap that uses write pipelines only
    MAX_REMAPPED_ATTACHMENTS_WITH_GAP_WRITE_ONLY,

    // Test maximum remapped attachments with gap that uses write then read pipelines
    MAX_REMAPPED_ATTACHMENTS_WITH_GAP_WRITE_THEN_READ,
};

bool isRemapSingle(TestType testType)
{
    return (testType == TestType::REMAP_SINGLE_ATTACHMENT_MONOLITHIC ||
            testType == TestType::REMAP_SINGLE_ATTACHMENT_FAST_LIB ||
            testType == TestType::REMAP_SINGLE_ATTACHMENT_SHADER_OBJECT);
}

bool isInteractionWithShaderObjOrRemapSingle(TestType testType)
{
    return (testType == TestType::INTERACTION_WITH_SHADER_OBJECT || isRemapSingle(testType));
}

bool isConstructionTypeInvariant(TestType testType)
{
    return (testType == TestType::INTERACTION_WITH_GRAPHICS_PIPELINE_LIBRARY ||
            testType == TestType::FEEDBACK_LOOP_ESO || isInteractionWithShaderObjOrRemapSingle(testType));
}

PipelineConstructionType getRemapSingleConstructionType(TestType testType)
{
    if (testType == TestType::REMAP_SINGLE_ATTACHMENT_MONOLITHIC)
        return PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC;
    if (testType == TestType::REMAP_SINGLE_ATTACHMENT_FAST_LIB)
        return PIPELINE_CONSTRUCTION_TYPE_FAST_LINKED_LIBRARY;
    if (testType == TestType::REMAP_SINGLE_ATTACHMENT_SHADER_OBJECT)
        return PIPELINE_CONSTRUCTION_TYPE_SHADER_OBJECT_UNLINKED_SPIRV;

    return PIPELINE_CONSTRUCTION_TYPE_SHADER_OBJECT_UNLINKED_BINARY;
}

// During test creation we dont know what is the maximal number of input attachments.
// To be able to test maximal number of attachments we need to construct shaders for all possible
// numbers of input attachments. This number must also not be greater then maxColorAttachments.
static uint32_t inputAttachmentsPossibleValues[] = {4, 5, 6, 7, 8, 9, 10, 16, 17, 18};

using ImageWithMemorySp  = de::SharedPtr<ImageWithMemory>;
using BufferWithMemorySp = de::SharedPtr<BufferWithMemory>;
using VkImageViewSp      = de::SharedPtr<Move<VkImageView>>;

ImageWithMemorySp createImage(Context &context, uint32_t renderSize, VkFormat format, VkImageUsageFlags usage)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    VkDevice device           = context.getDevice();
    Allocator &memAlloc       = context.getDefaultAllocator();
    VkExtent3D extent         = makeExtent3D(renderSize, renderSize, 1u);

    const VkImageCreateInfo imageCreateInfo{
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                             // const void* pNext;
        0u,                                  // VkImageCreateFlags flags;
        VK_IMAGE_TYPE_2D,                    // VkImageType imageType;
        format,                              // VkFormat format;
        extent,                              // VkExtent3D extent;
        1u,                                  // uint32_t mipLevels;
        1u,                                  // uint32_t arrayLayers;
        VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits samples;
        VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling tiling;
        usage,                               // VkImageUsageFlags usage;
        VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode sharingMode;
        0u,                                  // uint32_t queueFamilyIndexCount;
        nullptr,                             // const uint32_t* pQueueFamilyIndices;
        VK_IMAGE_LAYOUT_UNDEFINED,           // VkImageLayout initialLayout;
    };

    return ImageWithMemorySp(new ImageWithMemory(vk, device, memAlloc, imageCreateInfo, MemoryRequirement::Any));
}

class BasicLocalReadTestInstance : public vkt::TestInstance
{
public:
    BasicLocalReadTestInstance(Context &context, TestType testType, SharedGroupParams sgp);
    ~BasicLocalReadTestInstance() = default;

protected:
    tcu::TestStatus iterate(void) override;

private:
    void CalculateExpectedValues(void);
    bool UseColorWriteEnable(void) const;
    uint32_t GetRemappedColorAttachment(uint32_t inputDrawId, uint32_t location) const;
    uint32_t GetRemappedColorInputAttachment(uint32_t outputDrawId, uint32_t inputAttachmentIdx) const;

    const SharedGroupParams m_groupParams;
    const TestType m_testType;
    const uint32_t m_renderSize;
    VkFormat m_dsFormat;
    VkImageAspectFlags m_dsAspectMask;
    VkClearValue m_dsClearValue;

    uint32_t m_colorAttachmentCount;
    uint32_t m_inputDrawsCount;
    uint32_t m_outputDrawsCount;
    std::string m_writeFragName;
    std::string m_readFragName;
    std::vector<std::vector<uint32_t>> m_colorAttachmentLocations;
    std::vector<std::vector<uint32_t>> m_colorAttachmentInputIndices;
    uint32_t m_depthInputAttachmentIndex;
    uint32_t m_stencilInputAttachmentIndex;
    const VkBool32 m_colorWriteEnables[4];
    VkBool32 m_useMapping;
    VkBool32 m_useDepthInReadFrag;
    VkBool32 m_useStencilInReadFrag;
    std::vector<uint32_t> m_expectedValues;
};

BasicLocalReadTestInstance::BasicLocalReadTestInstance(Context &context, TestType testType, SharedGroupParams sgp)
    : vkt::TestInstance(context)
    , m_groupParams(sgp)
    , m_testType(testType)
    , m_renderSize(16)
    , m_dsFormat(VK_FORMAT_D24_UNORM_S8_UINT)
    , m_dsAspectMask(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)
    , m_dsClearValue(makeClearValueDepthStencil(0.0f, 0))
    , m_colorAttachmentCount(4)
    , m_inputDrawsCount(1)
    , m_outputDrawsCount(1)
    , m_writeFragName("frag0")
    , m_readFragName("frag1")
    , m_colorAttachmentLocations{{0, 1, 2, 3}}
    , m_colorAttachmentInputIndices{{0, 1, 2, 3}}
    , m_depthInputAttachmentIndex(4)
    , m_stencilInputAttachmentIndex(5)
    , m_colorWriteEnables{0, 1, 0, 1}
    , m_useMapping(true)
    , m_useDepthInReadFrag(true)
    , m_useStencilInReadFrag(true)
    , m_expectedValues{0}
{
    const InstanceInterface &vki                = m_context.getInstanceInterface();
    VkPhysicalDevice physicalDevice             = m_context.getPhysicalDevice();
    const VkPhysicalDeviceProperties properties = getPhysicalDeviceProperties(vki, physicalDevice);

    // pick depth stencil format (one of those two has to be supported)
    VkImageFormatProperties imageFormatProperties;
    if (vki.getPhysicalDeviceImageFormatProperties(
            physicalDevice, m_dsFormat, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT, 0,
            &imageFormatProperties))
    {
        m_dsFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
    }

    // by default all test read from depth attachment and some from stencil
    // but after promoting DRLR to vk1.4 reading depth/stencil is guarded by property
    bool readDepthStencil = (context.getEquivalentApiVersion() < VK_API_VERSION_1_4) ||
                            context.getDeviceVulkan14Properties().dynamicRenderingLocalReadDepthStencilAttachments;

    // setup test configuration - all test cases use same test instance code but with diferent parameters
    switch (m_testType)
    {
    case TestType::MAX_INPUT_ATTACHMENTS:
    {
        uint32_t dsAttachmentsCount = 2u * readDepthStencil;
        m_colorAttachmentCount      = deMinu32(properties.limits.maxColorAttachments,
                                               properties.limits.maxPerStageDescriptorInputAttachments - dsAttachmentsCount);

        // if this assert is trigered then shader for number m_colorAttachmentCount+2 was not prepared;
        // to fix this just add value of m_colorAttachmentCount+2 to the inputAttachmentsPossibleValues array on top of this file
        DE_ASSERT(std::find(std::begin(inputAttachmentsPossibleValues), std::end(inputAttachmentsPossibleValues),
                            m_colorAttachmentCount + dsAttachmentsCount) != std::end(inputAttachmentsPossibleValues));

        m_writeFragName += "_" + std::to_string(m_colorAttachmentCount);
        m_readFragName += "_" + std::to_string(m_colorAttachmentCount + dsAttachmentsCount);
        m_depthInputAttachmentIndex   = m_colorAttachmentCount;
        m_stencilInputAttachmentIndex = m_colorAttachmentCount + 1;

        m_colorAttachmentLocations[0].resize(m_colorAttachmentCount);
        m_colorAttachmentInputIndices[0].resize(m_colorAttachmentCount);
        for (uint32_t attIndex = 0; attIndex < m_colorAttachmentCount; ++attIndex)
        {
            m_colorAttachmentLocations[0][attIndex]    = attIndex;
            m_colorAttachmentInputIndices[0][attIndex] = attIndex;
        }
        break;
    }
    case TestType::MAX_ATTACHMENTS_REMAPPED_REPEATEDLY:
    {
        uint32_t dsAttachmentsCount = 2u * readDepthStencil;
        m_colorAttachmentCount      = deMinu32(properties.limits.maxColorAttachments,
                                               properties.limits.maxPerStageDescriptorInputAttachments - dsAttachmentsCount);
        m_inputDrawsCount           = m_colorAttachmentCount / 2u;
        m_colorAttachmentCount      = m_inputDrawsCount * 2u;
        m_outputDrawsCount          = 3;
        m_readFragName += "_" + std::to_string(m_colorAttachmentCount + dsAttachmentsCount);
        m_depthInputAttachmentIndex   = m_colorAttachmentCount;
        m_stencilInputAttachmentIndex = m_colorAttachmentCount + 1;

        // each input draw uses just two color attachments; each time its different pair that is always mapped to location 0 and 1
        m_colorAttachmentLocations.clear();
        m_colorAttachmentLocations.resize(m_inputDrawsCount,
                                          std::vector<uint32_t>(m_colorAttachmentCount, VK_ATTACHMENT_UNUSED));
        for (uint32_t inputDraw = 0; inputDraw < m_inputDrawsCount; ++inputDraw)
        {
            auto &colorAttachmentLocations       = m_colorAttachmentLocations[inputDraw];
            uint32_t index                       = 2u * inputDraw;
            colorAttachmentLocations[index]      = 0u;
            colorAttachmentLocations[index + 1u] = 1u;
        }

        // allocate space for all different remappings
        m_colorAttachmentInputIndices.resize(m_outputDrawsCount);
        for (auto &inputIndices : m_colorAttachmentInputIndices)
            inputIndices.resize(m_colorAttachmentCount);

        // each output draw will use all input attachments but remapped differently
        // first remapping: reversed order, from greatest index to smallest
        // second remapping: alternately takes the smallest not used index and then the largest not used index
        // third remapping: same order as index, from smallest index to greatest
        for (uint32_t attIndex = 0; attIndex < m_colorAttachmentCount; ++attIndex)
        {
            m_colorAttachmentInputIndices[0][attIndex] = m_colorAttachmentCount - 1 - attIndex;
            m_colorAttachmentInputIndices[1][attIndex] =
                (attIndex % 2) ? (m_colorAttachmentCount - 1 - attIndex / 2u) : (attIndex / 2u);
            m_colorAttachmentInputIndices[2][attIndex] = attIndex;
        }
        break;
    }
    case TestType::INPUT_ATTACHMENTS_WITHOUT_MAPPING:
    {
        m_useStencilInReadFrag        = false;
        m_colorAttachmentCount        = 3;
        m_useMapping                  = false;
        m_stencilInputAttachmentIndex = VK_ATTACHMENT_UNUSED;
        break;
    }
    case TestType::UNUSED_WRITEN_DISCARDED:
    {
        m_useStencilInReadFrag           = true;
        m_colorAttachmentCount           = 4;
        m_colorAttachmentLocations[0][0] = VK_ATTACHMENT_UNUSED;
        m_colorAttachmentLocations[0][2] = VK_ATTACHMENT_UNUSED;
        break;
    }
    case TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX:
    {
        m_useStencilInReadFrag        = true;
        m_colorAttachmentCount        = 2;
        m_depthInputAttachmentIndex   = VK_ATTACHMENT_UNUSED;
        m_stencilInputAttachmentIndex = VK_ATTACHMENT_UNUSED;
        break;
    }
    case TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_DEPTH_CLEAR:
    {
        m_dsFormat             = VK_FORMAT_D32_SFLOAT;
        m_dsAspectMask         = VK_IMAGE_ASPECT_DEPTH_BIT;
        m_dsClearValue         = makeClearValueDepthStencil(0.4f, 1);
        m_inputDrawsCount      = 0;
        m_useStencilInReadFrag = false;
        m_colorAttachmentCount = 0;
        break;
    }
    case TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_STENCIL_CLEAR:
    {
        m_dsFormat             = VK_FORMAT_S8_UINT;
        m_dsAspectMask         = VK_IMAGE_ASPECT_STENCIL_BIT;
        m_dsClearValue         = makeClearValueDepthStencil(0.6f, 5);
        m_inputDrawsCount      = 0;
        m_useDepthInReadFrag   = false;
        m_colorAttachmentCount = 0;
        break;
    }
    case TestType::DEPTH_STENCIL_MAPPING_TO_SAME_INDEX:
    {
        m_useStencilInReadFrag        = true;
        m_colorAttachmentCount        = 2;
        m_depthInputAttachmentIndex   = 2;
        m_stencilInputAttachmentIndex = 2;
        break;
    }
    case TestType::DEPTH_STENCIL_MAPPING_TO_LARGE_INDEX:
    {
        m_useStencilInReadFrag        = true;
        m_colorAttachmentCount        = 2;
        m_depthInputAttachmentIndex   = 20;
        m_stencilInputAttachmentIndex = 21;
        break;
    }
    case TestType::DEPTH_MAPPING_STENCIL_NOT:
    {
        m_useStencilInReadFrag        = false;
        m_colorAttachmentCount        = 4;
        m_depthInputAttachmentIndex   = 4;
        m_stencilInputAttachmentIndex = VK_ATTACHMENT_UNUSED;
        break;
    }
    case TestType::INTERACTION_WITH_COLOR_WRITE_ENABLE:
    {
        m_useStencilInReadFrag        = false;
        m_colorAttachmentCount        = 4;
        m_colorAttachmentLocations    = {{0, 3, 1, 2}};
        m_depthInputAttachmentIndex   = 4;
        m_stencilInputAttachmentIndex = VK_ATTACHMENT_UNUSED;
        break;
    }
    case TestType::INTERACTION_WITH_EXTENDED_DYNAMIC_STATE3:
    {
        m_useStencilInReadFrag        = false;
        m_colorAttachmentCount        = 4;
        m_colorAttachmentLocations    = {{0, 3, 1, 2}};
        m_depthInputAttachmentIndex   = 4;
        m_stencilInputAttachmentIndex = VK_ATTACHMENT_UNUSED;
        break;
    }
    default:
        DE_ASSERT(false);
        break;
    }

    // overwrite some of configuration for vk1.4 when dynamicRenderingLocalReadDepthStencilAttachments
    // property is not available to allow some test to be executed without depth/stencil attachment
    if (!readDepthStencil)
    {
        if (m_useDepthInReadFrag || m_useStencilInReadFrag)
            m_readFragName += "_no_ds";

        m_useDepthInReadFrag          = false;
        m_useStencilInReadFrag        = false;
        m_depthInputAttachmentIndex   = VK_ATTACHMENT_UNUSED;
        m_stencilInputAttachmentIndex = VK_ATTACHMENT_UNUSED;
    }

    CalculateExpectedValues();
}

uint32_t BasicLocalReadTestInstance::GetRemappedColorAttachment(uint32_t inputDrawId, uint32_t location) const
{
    uint32_t attIndexRemaped = VK_ATTACHMENT_UNUSED;

    // Find the remapped attachment index of a output color with decorator location = colorIdx in generateWriteFragSource
    for (uint32_t i = 0; i < m_colorAttachmentCount; i++)
    {
        if (location == m_colorAttachmentLocations[inputDrawId][i])
        {
            attIndexRemaped = i;
            break;
        }
    }

    return attIndexRemaped;
}

uint32_t BasicLocalReadTestInstance::GetRemappedColorInputAttachment(uint32_t outputDrawId,
                                                                     uint32_t inputAttachmentIdx) const
{
    // perform same operation as in frag1_* shader to calculate final expected value
    uint32_t attIndexRemaped = VK_ATTACHMENT_UNUSED;

    for (uint32_t i = 0; i < m_colorAttachmentCount; i++)
    {
        if (inputAttachmentIdx == m_colorAttachmentInputIndices[outputDrawId][i])
        {
            attIndexRemaped = i;
            break;
        }
    }

    DE_ASSERT(attIndexRemaped != VK_ATTACHMENT_UNUSED);

    return attIndexRemaped;
}

void BasicLocalReadTestInstance::CalculateExpectedValues()
{
    // generate same valueas for each attachment as in frag0_* shader
    std::vector<uint32_t> valuesPerColorAttachment(m_colorAttachmentCount, 0);

    for (uint32_t inputDraw = 0; inputDraw < m_inputDrawsCount; ++inputDraw)
    {
        for (uint32_t colorIdx = 0; colorIdx < m_colorAttachmentCount / m_inputDrawsCount; colorIdx++)
        {
            uint32_t outColor        = 0;
            uint32_t attIndexRemaped = GetRemappedColorAttachment(inputDraw, colorIdx);

            // Calculate the shader ouput in generateWriteFragSource
            if ((UseColorWriteEnable() == false) || (m_colorWriteEnables[attIndexRemaped] == 1))
            {
                outColor = (2u * inputDraw + colorIdx + 1u) * (2u * inputDraw + colorIdx + 1u);
            }

            // Write color output to the remapped attachment
            if (attIndexRemaped != VK_ATTACHMENT_UNUSED)
            {
                valuesPerColorAttachment[attIndexRemaped] = outColor;
            }
        }
    }

    // calculate expected values for all three output draws, same as it will be done in frag1_* shader
    m_expectedValues.resize(m_outputDrawsCount);

    for (uint32_t outputDraw = 0; outputDraw < m_outputDrawsCount; ++outputDraw)
    {
        // Depth read is 0.6 and stencil read is 1, except:
        //
        // * For DEPTH_STENCIL_MAPPING_TO_NO_INDEX_DEPTH_CLEAR, depth is cleared to 0.4f.  The draw
        //   call still outputs 0.6f to depth, but should read 0.4f from input.
        // * For DEPTH_STENCIL_MAPPING_TO_NO_INDEX_STENCIL_CLEAR, stencil is cleared to 5.  The draw
        //   call modifies stencil, but should still read back 5.
        const uint32_t depthRead = static_cast<uint32_t>(
            (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_DEPTH_CLEAR ? 0.4f : 0.6f) * 1000);
        const uint32_t stencilRead = m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_STENCIL_CLEAR ? 5 : 1;

        if (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX)
        {
            // Depth read and stencil read are both enabled
            m_expectedValues[outputDraw] = depthRead + stencilRead * 100;
        }
        else if ((m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_SAME_INDEX) ||
                 (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_LARGE_INDEX) ||
                 (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_DEPTH_CLEAR) ||
                 (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_STENCIL_CLEAR))
        {
            m_expectedValues[outputDraw] = m_useDepthInReadFrag * depthRead + m_useStencilInReadFrag * stencilRead;
        }
        else
        {
            m_expectedValues[outputDraw] =
                (m_useDepthInReadFrag * depthRead) + (m_useStencilInReadFrag * stencilRead * 1000);
        }

        // each output draw uses all attachments but remaped differently
        for (uint32_t attIndex = 0; attIndex < m_colorAttachmentCount; ++attIndex)
        {
            uint32_t attIndexRemaped = GetRemappedColorInputAttachment(outputDraw, attIndex);

            if (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX)
            {
                // Accumulate inColor_i, in which inColor_i is the color attachment with location = i in shader
                m_expectedValues[outputDraw] += valuesPerColorAttachment[attIndexRemaped];
            }
            else if ((m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_SAME_INDEX) ||
                     (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_LARGE_INDEX))
            {
                // No color is read
                break;
            }
            else
            {
                // Accumulate i * inColor_i, in which inColor_i is the color attachment with location = i in shader
                m_expectedValues[outputDraw] += (attIndex + 1u) * valuesPerColorAttachment[attIndexRemaped];
            }
        }
    }
}

bool BasicLocalReadTestInstance::UseColorWriteEnable() const
{
    return (m_testType == TestType::INTERACTION_WITH_COLOR_WRITE_ENABLE) ? true : false;
}

tcu::TestStatus BasicLocalReadTestInstance::iterate(void)
{
    const InstanceInterface &vki           = m_context.getInstanceInterface();
    const VkPhysicalDevice physicalDevice  = m_context.getPhysicalDevice();
    const DeviceInterface &vk              = m_context.getDeviceInterface();
    const VkDevice device                  = m_context.getDevice();
    const auto &deviceExtensions           = m_context.getDeviceExtensions();
    Allocator &memAlloc                    = m_context.getDefaultAllocator();
    VkQueue queue                          = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex        = m_context.getUniversalQueueFamilyIndex();
    const VkImageSubresourceRange colorSRR = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const VkImageSubresourceRange dSRR     = makeImageSubresourceRange(VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 1u, 0u, 1u);
    const VkImageSubresourceRange sSRR     = makeImageSubresourceRange(VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u, 0u, 1u);
    const VkImageSubresourceRange dsSRR    = makeImageSubresourceRange(m_dsAspectMask, 0u, 1u, 0u, 1u);
    const auto actualSampleCount           = VK_SAMPLE_COUNT_1_BIT;

    const std::vector<VkViewport> viewports{makeViewport(m_renderSize, m_renderSize)};
    const std::vector<VkRect2D> scissors{makeRect2D(m_renderSize, m_renderSize)};

    const bool useDepthAspect      = (m_dsAspectMask & VK_IMAGE_ASPECT_DEPTH_BIT);
    const bool useStencilAspect    = (m_dsAspectMask & VK_IMAGE_ASPECT_STENCIL_BIT);
    const bool useColorWriteEnable = UseColorWriteEnable();
    const bool useUseExtendedDynamicState3(m_testType == TestType::INTERACTION_WITH_EXTENDED_DYNAMIC_STATE3);

    // define few structures that will be modified and reused in multiple places
    VkImageMemoryBarrier colorImageBarrier =
        makeImageMemoryBarrier(0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR, VK_NULL_HANDLE, colorSRR);
    VkImageMemoryBarrier dsImageBarrier =
        makeImageMemoryBarrier(0, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR, VK_NULL_HANDLE, dsSRR);
    VkMemoryBarrier memoryBarrier =
        makeMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                          VK_ACCESS_INPUT_ATTACHMENT_READ_BIT);

    VkRenderingAttachmentInfo depthStencilAttachment{
        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, // VkStructureType sType;
        nullptr,                                     // const void* pNext;
        VK_NULL_HANDLE,                              // VkImageView imageView;
        VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR,    // VkImageLayout imageLayout;
        VK_RESOLVE_MODE_NONE,                        // VkResolveModeFlagBits resolveMode;
        VK_NULL_HANDLE,                              // VkImageView resolveImageView;
        VK_IMAGE_LAYOUT_UNDEFINED,                   // VkImageLayout resolveImageLayout;
        VK_ATTACHMENT_LOAD_OP_CLEAR,                 // VkAttachmentLoadOp loadOp;
        VK_ATTACHMENT_STORE_OP_STORE,                // VkAttachmentStoreOp storeOp;
        m_dsClearValue                               // VkClearValue clearValue;
    };
    VkImageUsageFlags imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT |
                                   VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkDescriptorImageInfo depthImageDescriptor(
        makeDescriptorImageInfo(VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR));
    VkDescriptorImageInfo stencilImageDescriptor(depthImageDescriptor);

    // construct required containers
    std::vector<ImageWithMemorySp> images(m_colorAttachmentCount + 1,
                                          ImageWithMemorySp()); // +1 for depth+stencil image
    std::vector<VkImageViewSp> imageViews(m_colorAttachmentCount + 3,
                                          VkImageViewSp()); // +3 for separate depth and stencil and depth+stencil
    std::vector<VkFormat> colorImageFormats(m_colorAttachmentCount, VK_FORMAT_R32_UINT);
    std::vector<VkImageMemoryBarrier> colorImageBarriers(m_colorAttachmentCount, colorImageBarrier);
    std::vector<VkRenderingAttachmentInfo> colorAttachments(m_colorAttachmentCount, depthStencilAttachment);
    std::vector<VkDescriptorImageInfo> colorImageDescriptors(m_colorAttachmentCount, depthImageDescriptor);
    std::vector<BufferWithMemorySp> outputBuffers(m_outputDrawsCount, BufferWithMemorySp());
    using GraphicsPipelineWrapperPtr = std::unique_ptr<GraphicsPipelineWrapper>;
    std::vector<GraphicsPipelineWrapperPtr> writeGraphicsPipelines(m_inputDrawsCount);
    std::vector<GraphicsPipelineWrapperPtr> readGraphicsPipelines(m_outputDrawsCount);

    auto setupImageViewSp = [&](VkImage image, VkFormat format, const VkImageSubresourceRange &srr)
    {
        return VkImageViewSp(
            new vk::Move<VkImageView>(makeImageView(vk, device, image, VK_IMAGE_VIEW_TYPE_2D, format, srr)));
    };

    // create images and image views for color attachments and use same loop to fill other needed containers
    for (uint32_t attIndex = 0; attIndex < m_colorAttachmentCount; ++attIndex)
    {
        images[attIndex]     = createImage(m_context, m_renderSize, colorImageFormats[attIndex], imageUsage);
        imageViews[attIndex] = setupImageViewSp(**images[attIndex], colorImageFormats[attIndex], colorSRR);

        colorImageBarriers[attIndex].image        = **images[attIndex];
        colorAttachments[attIndex].imageView      = **imageViews[attIndex];
        colorImageDescriptors[attIndex].imageView = **imageViews[attIndex];
    }

    // create image and image views for depth/stencil attachments
    uint32_t dsIndex = m_colorAttachmentCount;
    images[dsIndex]  = createImage(m_context, m_renderSize, m_dsFormat,
                                   VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT |
                                       VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    if (useDepthAspect)
    {
        imageViews[dsIndex]            = setupImageViewSp(**images[dsIndex], m_dsFormat, dSRR);
        depthImageDescriptor.imageView = **imageViews[dsIndex];
    }
    if (useStencilAspect)
    {
        imageViews[dsIndex + useDepthAspect] = setupImageViewSp(**images[dsIndex], m_dsFormat, sSRR);
        stencilImageDescriptor.imageView     = **imageViews[dsIndex + useDepthAspect];
    }
    imageViews[dsIndex + useDepthAspect + useStencilAspect] = setupImageViewSp(**images[dsIndex], m_dsFormat, dsSRR);
    dsImageBarrier.image                                    = **images[dsIndex];
    depthStencilAttachment.imageView                        = **imageViews[dsIndex + useDepthAspect + useStencilAspect];

    // define buffers for output
    const VkDeviceSize outputBufferSize = static_cast<VkDeviceSize>(m_renderSize * m_renderSize * sizeof(uint32_t));
    const VkBufferCreateInfo bufferCreateInfo =
        makeBufferCreateInfo(outputBufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    for (uint32_t buffIndex = 0; buffIndex < m_outputDrawsCount; ++buffIndex)
        outputBuffers[buffIndex] = BufferWithMemorySp(
            new BufferWithMemory(vk, device, memAlloc, bufferCreateInfo, MemoryRequirement::HostVisible));

    // create descriptors, they are needed just for read pipelines (usually there is just one read pipeline)
    Move<VkDescriptorPool> descriptorPool =
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, (m_colorAttachmentCount + 2u) * m_outputDrawsCount)
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_outputDrawsCount)
            .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 2u * m_outputDrawsCount);

    // first descriptor set contains all input attachments
    DescriptorSetLayoutBuilder descriptorSetLayoutABuilder;
    for (uint32_t attIndex = 0; attIndex < m_colorAttachmentCount + 2; ++attIndex)
        descriptorSetLayoutABuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT);
    Move<VkDescriptorSetLayout> descriptorSetLayoutA = descriptorSetLayoutABuilder.build(vk, device);

    // second and following descriptor sets contain just single output buffer each
    Move<VkDescriptorSetLayout> descriptorSetLayoutB =
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(vk, device);

    std::vector<Move<VkDescriptorSet>> bufferDescriptorSets(m_outputDrawsCount);
    std::vector<Move<VkDescriptorSet>> inputAttachmentsDescriptorSets(m_outputDrawsCount);
    for (uint32_t i = 0; i < m_outputDrawsCount; ++i)
    {
        inputAttachmentsDescriptorSets[i] = makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayoutA);
        bufferDescriptorSets[i]           = makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayoutB);
    }

    // set descriptor sets for all input attachments
    using DSLocation = DescriptorSetUpdateBuilder::Location;
    DescriptorSetUpdateBuilder descriptorSetUpdateBuilder;
    for (uint32_t i = 0; i < m_outputDrawsCount; ++i)
    {
        // content of the descriptor set with input attachment bindings must be consistent with the remapping
        for (uint32_t attIndex = 0; attIndex < m_colorAttachmentCount; ++attIndex)
        {
            uint32_t remapedIndex = GetRemappedColorInputAttachment(i, attIndex);

            descriptorSetUpdateBuilder.writeSingle(*inputAttachmentsDescriptorSets[i], DSLocation::binding(attIndex),
                                                   VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT,
                                                   &colorImageDescriptors[remapedIndex]);
        }
        if (useDepthAspect)
            descriptorSetUpdateBuilder.writeSingle(*inputAttachmentsDescriptorSets[i],
                                                   DSLocation::binding(m_colorAttachmentCount),
                                                   VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &depthImageDescriptor);
        if (useStencilAspect)
            descriptorSetUpdateBuilder.writeSingle(*inputAttachmentsDescriptorSets[i],
                                                   DSLocation::binding(m_colorAttachmentCount + useDepthAspect),
                                                   VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &stencilImageDescriptor);
    }

    // set descriptor sets for all output buffers
    VkDescriptorBufferInfo bufferInfo = makeDescriptorBufferInfo(VK_NULL_HANDLE, 0u, VK_WHOLE_SIZE);
    for (uint32_t buffIndex = 0; buffIndex < m_outputDrawsCount; ++buffIndex)
    {
        bufferInfo.buffer = **outputBuffers[buffIndex];
        descriptorSetUpdateBuilder.writeSingle(*bufferDescriptorSets[buffIndex], DSLocation::binding(0),
                                               VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufferInfo);
    }

    // update descriptor sets
    descriptorSetUpdateBuilder.update(vk, device);

    // reuse MAX_INPUT_ATTACHMENTS case to also test pColorAttachmentInputIndices set to NULL
    if (m_testType == TestType::MAX_INPUT_ATTACHMENTS)
        m_colorAttachmentInputIndices[0].clear();

    // create components for pipelines
    const VkPushConstantRange pushConstantRange             = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4};
    std::vector<VkDescriptorSetLayout> descriptorSetLayouts = {*descriptorSetLayoutA, *descriptorSetLayoutB};
    const PipelineConstructionType pipelineType             = m_groupParams->pipelineConstructionType;
    PipelineLayoutWrapper writePipelineLayout(pipelineType, vk, device, 0u, nullptr, 1u, &pushConstantRange);
    PipelineLayoutWrapper readPipelineLayout(pipelineType, vk, device, de::sizeU32(descriptorSetLayouts),
                                             de::dataOrNull(descriptorSetLayouts));
    auto &bc = m_context.getBinaryCollection();
    ShaderWrapper vertShader(vk, device, bc.get("vert"));
    ShaderWrapper writeFragShader(vk, device, bc.get(m_writeFragName));
    ShaderWrapper readFragShader(vk, device, bc.get(m_readFragName));

    // define empty VertexInputState, full screen quad will be generated in vertex shader
    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    // define ColorBlendState so that we can write to multiple color attachments
    const VkPipelineColorBlendAttachmentState colorBlendAttachmentState{0,
                                                                        VK_BLEND_FACTOR_ZERO,
                                                                        VK_BLEND_FACTOR_ZERO,
                                                                        VK_BLEND_OP_ADD,
                                                                        VK_BLEND_FACTOR_ZERO,
                                                                        VK_BLEND_FACTOR_ZERO,
                                                                        VK_BLEND_OP_ADD,
                                                                        0xf};
    std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachmentStates(m_colorAttachmentCount,
                                                                                colorBlendAttachmentState);
    VkPipelineColorBlendStateCreateInfo colorBlendStateCreateInfo = initVulkanStructure();
    colorBlendStateCreateInfo.attachmentCount                     = (uint32_t)colorBlendAttachmentStates.size();
    colorBlendStateCreateInfo.pAttachments                        = colorBlendAttachmentStates.data();

    // define MultisampleState, it is only needed to test if CmdSetRasterizationSamplesEXT does not affect local_read remappings
    VkPipelineMultisampleStateCreateInfo multisampleStateCreateInfo = initVulkanStructure();
    multisampleStateCreateInfo.rasterizationSamples =
        useUseExtendedDynamicState3 ? static_cast<VkSampleCountFlagBits>(actualSampleCount << 1) : actualSampleCount;
    multisampleStateCreateInfo.minSampleShading = 1.0f;

    // define DepthStencilState so that we can write to depth and stencil attachments
    const VkStencilOpState stencilOpState{
        VK_STENCIL_OP_KEEP,                // VkStencilOp                                 failOp
        VK_STENCIL_OP_INCREMENT_AND_CLAMP, // VkStencilOp                                 passOp
        VK_STENCIL_OP_KEEP,                // VkStencilOp                                 depthFailOp
        VK_COMPARE_OP_ALWAYS,              // VkCompareOp                                 compareOp
        0xffu,                             // uint32_t                                    compareMask
        0xffu,                             // uint32_t                                    writeMask
        0                                  // uint32_t                                    reference
    };
    VkPipelineDepthStencilStateCreateInfo depthStencilStateCreateInfo{
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, // VkStructureType                        sType
        nullptr,                                                    // const void*                            pNext
        0u,                                                         // VkPipelineDepthStencilStateCreateFlags flags
        useDepthAspect,        // VkBool32                               depthTestEnable
        VK_TRUE,               // VkBool32                               depthWriteEnable
        VK_COMPARE_OP_GREATER, // VkCompareOp                            depthCompareOp
        VK_FALSE,              // VkBool32                               depthBoundsTestEnable
        useStencilAspect,      // VkBool32                               stencilTestEnable
        stencilOpState,        // VkStencilOpState                       front
        stencilOpState,        // VkStencilOpState                       back
        0.0f,                  // float                                  minDepthBounds
        1.0f,                  // float                                  maxDepthBounds
    };

    VkDynamicState dynamicState = VK_DYNAMIC_STATE_COLOR_WRITE_ENABLE_EXT;
    if (useUseExtendedDynamicState3)
        dynamicState = VK_DYNAMIC_STATE_RASTERIZATION_SAMPLES_EXT;
    VkPipelineDynamicStateCreateInfo dynamicStateCreateInfo{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, // VkStructureType                      sType
        nullptr,                                              // const void*                          pNext
        0u,                                                   // VkPipelineDynamicStateCreateFlags    flags
        1u,                                                   // uint32_t                             dynamicStateCount
        &dynamicState                                         // const VkDynamicState*                pDynamicStates
    };
    VkPipelineDynamicStateCreateInfo *writeDynamicStateCreateInfo = nullptr;
    if (useColorWriteEnable || useUseExtendedDynamicState3)
        writeDynamicStateCreateInfo = &dynamicStateCreateInfo;

    VkRenderingAttachmentLocationInfoKHR renderingAttachmentLocationInfo{
        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_LOCATION_INFO_KHR, nullptr, m_colorAttachmentCount, nullptr};
    bool useDSInputAttachmentIndex(useDepthAspect && useStencilAspect);
    VkRenderingInputAttachmentIndexInfoKHR renderingInputAttachmentIndexInfo{
        VK_STRUCTURE_TYPE_RENDERING_INPUT_ATTACHMENT_INDEX_INFO_KHR,
        nullptr,
        m_colorAttachmentCount,
        nullptr,
        (useDSInputAttachmentIndex) ? &m_depthInputAttachmentIndex : nullptr,
        (useDSInputAttachmentIndex) ? &m_stencilInputAttachmentIndex : nullptr};
    VkPipelineRenderingCreateInfo renderingCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR,
                                                      nullptr,
                                                      0u,
                                                      (uint32_t)colorImageFormats.size(),
                                                      colorImageFormats.data(),
                                                      useDepthAspect ? m_dsFormat : VK_FORMAT_UNDEFINED,
                                                      useStencilAspect ? m_dsFormat : VK_FORMAT_UNDEFINED};

    // set attachment locations remapping for write pipelines
    const RenderingAttachmentLocationInfoWrapper pipelineAttachmentLocationInfo(
        m_useMapping ? &renderingAttachmentLocationInfo : nullptr);
    const RenderingInputAttachmentIndexInfoWrapper pipelineInputAttachmentIndexInfo(
        m_useMapping ? &renderingInputAttachmentIndexInfo : nullptr);

    // create write pipelines that writes to color attachments
    for (uint32_t pipelineIndex = 0; pipelineIndex < m_inputDrawsCount; ++pipelineIndex)
    {
        renderingAttachmentLocationInfo.pColorAttachmentLocations = m_colorAttachmentLocations[pipelineIndex].data();

        writeGraphicsPipelines[pipelineIndex].reset(
            new GraphicsPipelineWrapper(vki, vk, physicalDevice, device, deviceExtensions, pipelineType));
        writeGraphicsPipelines[pipelineIndex]
            ->setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
            .setDefaultRasterizationState()
            .setDynamicState(writeDynamicStateCreateInfo)
            .setMonolithicPipelineLayout(writePipelineLayout)
            .setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(viewports, scissors, writePipelineLayout, VK_NULL_HANDLE, 0u, vertShader,
                                              0, {}, {}, {}, 0, nullptr, &renderingCreateInfo)
            .setupFragmentShaderState(writePipelineLayout, VK_NULL_HANDLE, 0u, writeFragShader,
                                      &depthStencilStateCreateInfo, &multisampleStateCreateInfo)
            .setupFragmentOutputState(VK_NULL_HANDLE, 0u, &colorBlendStateCreateInfo, &multisampleStateCreateInfo,
                                      VK_NULL_HANDLE, {}, pipelineAttachmentLocationInfo)
            .buildPipeline();

        // write to depth and stencil only in first pipeline
        depthStencilStateCreateInfo.depthTestEnable   = false;
        depthStencilStateCreateInfo.stencilTestEnable = false;
    }

    // read pipelines don't write to the color attachments
    for (auto &cb : colorBlendAttachmentStates)
        cb.colorWriteMask = 0;

    // Per spec, if either of pDepthInputAttachmentIndex or pStencilInputAttachmentIndex are
    // set to NULL it means that these are only accessible in the shader if the shader does not
    // associate these input attachments with an InputAttachmentIndex.
    if (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX)
    {
        renderingInputAttachmentIndexInfo.pDepthInputAttachmentIndex   = NULL;
        renderingInputAttachmentIndexInfo.pStencilInputAttachmentIndex = NULL;
    }

    uint32_t subpass = (m_inputDrawsCount > 0);
    for (uint32_t pipelineIndex = 0; pipelineIndex < m_outputDrawsCount; ++pipelineIndex)
    {
        // In some depth/stencil input tests, simultaneously write to depth/stencil.  The read
        // should happen before depth/stencil write.
        const bool writeToDepthStencil = m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_DEPTH_CLEAR ||
                                         m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_STENCIL_CLEAR;
        VkPipelineDepthStencilStateCreateInfo depthStencilOverwriteState = depthStencilStateCreateInfo;
        depthStencilOverwriteState.depthCompareOp                        = VK_COMPARE_OP_ALWAYS;
        depthStencilOverwriteState.front.failOp                          = depthStencilOverwriteState.front.passOp =
            depthStencilOverwriteState.front.depthFailOp                 = depthStencilOverwriteState.back.failOp =
                depthStencilOverwriteState.back.passOp                   = depthStencilOverwriteState.back.depthFailOp =
                    VK_STENCIL_OP_INCREMENT_AND_CLAMP;

        renderingInputAttachmentIndexInfo.pColorAttachmentInputIndices =
            de::dataOrNull(m_colorAttachmentInputIndices[pipelineIndex]);
        readGraphicsPipelines[pipelineIndex].reset(
            new GraphicsPipelineWrapper(vki, vk, physicalDevice, device, deviceExtensions, pipelineType));
        readGraphicsPipelines[pipelineIndex]
            ->setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
            .setDefaultRasterizationState()
            .setDefaultDepthStencilState()
            .setDefaultMultisampleState()
            .setMonolithicPipelineLayout(readPipelineLayout)
            .setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(viewports, scissors, readPipelineLayout, VK_NULL_HANDLE, subpass,
                                              vertShader, 0, {}, {}, {}, 0, nullptr, &renderingCreateInfo)
            .setupFragmentShaderState(readPipelineLayout, VK_NULL_HANDLE, subpass, readFragShader,
                                      writeToDepthStencil ? &depthStencilOverwriteState : nullptr, nullptr, nullptr,
                                      VK_NULL_HANDLE, {}, pipelineInputAttachmentIndexInfo)
            .setupFragmentOutputState(VK_NULL_HANDLE, subpass, &colorBlendStateCreateInfo)
            .buildPipeline();
    }

    VkRenderingInfo renderingInfo = initVulkanStructure();
    renderingInfo.flags =
        (m_groupParams->useSecondaryCmdBuffer ? VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT : 0);
    renderingInfo.renderArea           = scissors[0];
    renderingInfo.layerCount           = 1;
    renderingInfo.colorAttachmentCount = (uint32_t)colorAttachments.size();
    renderingInfo.pColorAttachments    = colorAttachments.data();
    if (useDepthAspect)
        renderingInfo.pDepthAttachment = &depthStencilAttachment;
    if (useStencilAspect)
        renderingInfo.pStencilAttachment = &depthStencilAttachment;

    const auto recordInputRP = [&](VkCommandBuffer cmd, uint32_t index)
    {
        writeGraphicsPipelines[index]->bind(cmd);

        if (useColorWriteEnable)
            vk.cmdSetColorWriteEnableEXT(cmd, 4u, m_colorWriteEnables);
        if (useUseExtendedDynamicState3)
            vk.cmdSetRasterizationSamplesEXT(cmd, actualSampleCount);

        vk.cmdPushConstants(cmd, *writePipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4, &index);

        vk.cmdDraw(cmd, 4u, 1u, 0u, 0u);
    };

    const auto recordOutputRP = [&](VkCommandBuffer cmd, uint32_t index)
    {
        VkDescriptorSet descriptorSets[] = {*inputAttachmentsDescriptorSets[index], *bufferDescriptorSets[index]};

        readGraphicsPipelines[index]->bind(cmd);
        vk.cmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, *readPipelineLayout, 0u, 2u, descriptorSets, 0u,
                                 nullptr);

        vk.cmdDraw(cmd, 4u, 1u, 0u, 0u);
    };

    auto commandPool = createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex);
    auto commandBuffer        = allocateCommandBuffer(vk, device, *commandPool, vk::VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    VkCommandBuffer cmdBuffer = *commandBuffer;

    using CmdBufferVec = std::vector<std::unique_ptr<Move<VkCommandBuffer>>>;
    CmdBufferVec inputSecondaries;
    CmdBufferVec outputSecondaries;

    if (m_groupParams->useSecondaryCmdBuffer)
    {
        DE_ASSERT(!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass);

        inputSecondaries.reserve(m_inputDrawsCount);
        outputSecondaries.reserve(m_outputDrawsCount);

        for (uint32_t i = 0u; i < m_inputDrawsCount; ++i)
        {
            inputSecondaries.emplace_back(new Move<VkCommandBuffer>(
                allocateCommandBuffer(vk, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY)));
            const auto cmd = inputSecondaries.back().get()->get();

            VkRenderingAttachmentLocationInfo locationInfo = renderingAttachmentLocationInfo;
            locationInfo.pNext                             = nullptr;
            locationInfo.pColorAttachmentLocations         = m_colorAttachmentLocations[i].data();

            const VkCommandBufferInheritanceRenderingInfo inheritanceRenderingInfo = {
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO,
                (m_useMapping ? &locationInfo : nullptr),
                0u,
                renderingInfo.viewMask,
                renderingCreateInfo.colorAttachmentCount,
                renderingCreateInfo.pColorAttachmentFormats,
                renderingCreateInfo.depthAttachmentFormat,
                renderingCreateInfo.stencilAttachmentFormat,
                actualSampleCount,
            };

            const VkCommandBufferInheritanceInfo inheritanceInfo = {
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO,
                &inheritanceRenderingInfo,
                VK_NULL_HANDLE,
                0u,
                VK_NULL_HANDLE,
                VK_FALSE,
                0u,
                0u,
            };

            const VkCommandBufferBeginInfo beginInfo = {
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                nullptr,
                VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT,
                &inheritanceInfo,
            };

            vk.beginCommandBuffer(cmd, &beginInfo);
            recordInputRP(cmd, i);
            endCommandBuffer(vk, cmd);
        }

        for (uint32_t i = 0u; i < m_outputDrawsCount; ++i)
        {
            outputSecondaries.emplace_back(new Move<VkCommandBuffer>(
                allocateCommandBuffer(vk, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY)));
            const auto cmd = outputSecondaries.back().get()->get();

            VkRenderingInputAttachmentIndexInfo attIndexInfo = renderingInputAttachmentIndexInfo;
            attIndexInfo.pNext                               = nullptr;
            attIndexInfo.pColorAttachmentInputIndices        = de::dataOrNull(m_colorAttachmentInputIndices[i]);

            const VkCommandBufferInheritanceRenderingInfo inheritanceRenderingInfo = {
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO,
                (m_useMapping ? &attIndexInfo : nullptr),
                0u,
                renderingInfo.viewMask,
                renderingCreateInfo.colorAttachmentCount,
                renderingCreateInfo.pColorAttachmentFormats,
                renderingCreateInfo.depthAttachmentFormat,
                renderingCreateInfo.stencilAttachmentFormat,
                actualSampleCount,
            };

            const VkCommandBufferInheritanceInfo inheritanceInfo = {
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO,
                &inheritanceRenderingInfo,
                VK_NULL_HANDLE,
                0u,
                VK_NULL_HANDLE,
                VK_FALSE,
                0u,
                0u,
            };

            const VkCommandBufferBeginInfo beginInfo = {
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                nullptr,
                VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT,
                &inheritanceInfo,
            };

            vk.beginCommandBuffer(cmd, &beginInfo);
            recordOutputRP(cmd, i);
            endCommandBuffer(vk, cmd);
        }
    }

    // record commands
    beginCommandBuffer(vk, cmdBuffer);

    // transition all images to proper layouts
    vk.cmdPipelineBarrier(cmdBuffer, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr,
                          (uint32_t)colorImageBarriers.size(), colorImageBarriers.data());
    vk.cmdPipelineBarrier(cmdBuffer, 0, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0, nullptr, 0, nullptr, 1u,
                          &dsImageBarrier);

    vk.cmdBeginRendering(cmdBuffer, &renderingInfo);

    // draw using write pipelines
    for (uint32_t pipelineIndex = 0; pipelineIndex < m_inputDrawsCount; ++pipelineIndex)
    {
        if (m_useMapping)
        {
            renderingAttachmentLocationInfo.pColorAttachmentLocations =
                m_colorAttachmentLocations[pipelineIndex].data();
            vk.cmdSetRenderingAttachmentLocations(cmdBuffer, &renderingAttachmentLocationInfo);
        }

        if (m_groupParams->useSecondaryCmdBuffer)
            vk.cmdExecuteCommands(cmdBuffer, 1u, &(inputSecondaries.at(pipelineIndex).get()->get()));
        else
            recordInputRP(cmdBuffer, pipelineIndex);
    }

    // finish rendering before next subpass
    vk.cmdPipelineBarrier(
        cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1u, &memoryBarrier, 0, 0, 0, 0);

    if (m_useMapping)
    {
        renderingAttachmentLocationInfo.pColorAttachmentLocations = nullptr;
        vk.cmdSetRenderingAttachmentLocations(cmdBuffer, &renderingAttachmentLocationInfo);
    }

    // draw using read pipelines
    for (uint32_t pipelineIndex = 0; pipelineIndex < m_outputDrawsCount; ++pipelineIndex)
    {
        if (m_useMapping)
        {
            renderingInputAttachmentIndexInfo.pColorAttachmentInputIndices =
                de::dataOrNull(m_colorAttachmentInputIndices[pipelineIndex]);
            vk.cmdSetRenderingInputAttachmentIndices(cmdBuffer, &renderingInputAttachmentIndexInfo);
        }

        if (m_groupParams->useSecondaryCmdBuffer)
            vk.cmdExecuteCommands(cmdBuffer, 1u, &(outputSecondaries.at(pipelineIndex).get()->get()));
        else
            recordOutputRP(cmdBuffer, pipelineIndex);
    }

    vk.cmdEndRendering(cmdBuffer);

    endCommandBuffer(vk, cmdBuffer);
    submitCommandsAndWait(vk, device, queue, cmdBuffer);

    // verify all output buffers
    bool allOk = true;
    auto &log  = m_context.getTestContext().getLog();
    DE_ASSERT(m_expectedValues.size() == m_outputDrawsCount);
    for (uint32_t buffIndex = 0; buffIndex < m_outputDrawsCount; ++buffIndex)
    {
        // get output buffer
        const Allocation &bufferAllocation = outputBuffers[buffIndex]->getAllocation();
        invalidateAlloc(vk, device, bufferAllocation);

        // validate result
        const uint32_t *bufferPtr = static_cast<uint32_t *>(bufferAllocation.getHostPtr());
        const uint32_t expected   = m_expectedValues[buffIndex];
        for (uint32_t i = 0; i < m_renderSize * m_renderSize; ++i)
        {
            if (bufferPtr[i] != expected)
            {
                log << tcu::TestLog::Message << "Result for buffer " << buffIndex << ": expected " << expected
                    << " got " << bufferPtr[i] << " at index " << i << tcu::TestLog::EndMessage;
                allOk = false;
                break;
            }
        }
    }

    if (allOk)
        return tcu::TestStatus::pass("Pass");

    // if there are no color attachments then we can't log them
    if (!m_colorAttachmentCount)
        return tcu::TestStatus::fail("Fail");

    const VkBufferCreateInfo attBufferCreateInfo =
        makeBufferCreateInfo(outputBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    BufferWithMemorySp attBuffer(
        new BufferWithMemory(vk, device, memAlloc, attBufferCreateInfo, MemoryRequirement::HostVisible));
    vk::VkBufferImageCopy region{0, 0, 0, {1, 0, 0, 1}, {0, 0, 0}, {1, 1, 1}};
    auto &barrier = colorImageBarriers[0];

    // reuse first barrier structure
    barrier.oldLayout     = VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR;
    barrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

    // log content of each color attachment
    for (uint32_t attIndex = 0; attIndex < m_colorAttachmentCount; ++attIndex)
    {
        barrier.image = **images[attIndex];
        commandBuffer = allocateCommandBuffer(vk, device, *commandPool, vk::VK_COMMAND_BUFFER_LEVEL_PRIMARY);
        cmdBuffer     = *commandBuffer;

        beginCommandBuffer(vk, cmdBuffer);
        vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0,
                              0, 1, &barrier);
        vk.cmdCopyImageToBuffer(cmdBuffer, barrier.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, **attBuffer, 1,
                                &region);
        endCommandBuffer(vk, cmdBuffer);

        submitCommandsAndWait(vk, device, queue, cmdBuffer);

        const Allocation &bufferAllocation = attBuffer->getAllocation();
        invalidateAlloc(vk, device, bufferAllocation);
        const uint32_t *bufferPtr = static_cast<uint32_t *>(bufferAllocation.getHostPtr());
        log << tcu::TestLog::Message << "Color attachment " << attIndex << " contains: " << bufferPtr[0]
            << tcu::TestLog::EndMessage;
    }

    return tcu::TestStatus::fail("Fail");
}

class MappingWithBlendStateTestInstance : public vkt::TestInstance
{
public:
    MappingWithBlendStateTestInstance(Context &context, const TestType testType, const SharedGroupParams grpParams);
    ~MappingWithBlendStateTestInstance() = default;

protected:
    tcu::TestStatus iterate(void) override;

private:
    const SharedGroupParams m_groupParams;
    const uint32_t m_renderSize;
};

MappingWithBlendStateTestInstance::MappingWithBlendStateTestInstance(Context &context, const TestType testType,
                                                                     const SharedGroupParams grpParams)
    : vkt::TestInstance(context)
    , m_groupParams(grpParams)
    , m_renderSize(16)
{
    DE_UNREF(testType);
}

tcu::TestStatus MappingWithBlendStateTestInstance::iterate()
{
    const InstanceInterface &vki           = m_context.getInstanceInterface();
    const VkPhysicalDevice physicalDevice  = m_context.getPhysicalDevice();
    const DeviceInterface &vk              = m_context.getDeviceInterface();
    const VkDevice device                  = m_context.getDevice();
    const auto &deviceExtensions           = m_context.getDeviceExtensions();
    Allocator &memAlloc                    = m_context.getDefaultAllocator();
    VkQueue queue                          = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex        = m_context.getUniversalQueueFamilyIndex();
    const VkFormat imageFormat             = VK_FORMAT_R8G8B8A8_UNORM;
    const tcu::TextureFormat textureFormat = mapVkFormat(imageFormat);
    const uint32_t colorAttachmentCount    = 4u;

    const VkImageSubresourceRange colorSRR = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const VkImageSubresourceLayers colorSL = makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const VkBufferImageCopy copyRegion     = makeBufferImageCopy({m_renderSize, m_renderSize, 1u}, colorSL);

    Move<VkCommandPool> commandPool =
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex);
    Move<VkCommandBuffer> commandBuffer =
        allocateCommandBuffer(vk, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    VkCommandBuffer cmdBuffer = *commandBuffer;

    Move<VkCommandBuffer> secondaryCommandBuffer;
    if (m_groupParams->useSecondaryCmdBuffer)
        secondaryCommandBuffer = allocateCommandBuffer(vk, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);

    const std::vector<VkViewport> viewports{makeViewport(m_renderSize, m_renderSize)};
    const std::vector<VkRect2D> scissors{makeRect2D(m_renderSize, m_renderSize)};

    const tcu::Vec4 clearValues[] // blend src color
        {
            {0.5f, 0.5f, 0.4f, 1.0f},
            {0.2f, 0.4f, 0.3f, 0.1f},
            {0.2f, 1.0f, 0.5f, 0.8f},
            {1.0f, 0.1f, 0.3f, 0.5f},
        };
    DE_ASSERT(DE_LENGTH_OF_ARRAY(clearValues) == colorAttachmentCount);

    const VkPipelineColorBlendAttachmentState colorBlendAttachmentStates[]{
        {1, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_SRC_ALPHA,
         VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_OP_MAX, 0xf},
        {1, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA, VK_BLEND_OP_SUBTRACT,
         VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_OP_ADD, 0xf},
        {1, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_MIN, VK_BLEND_FACTOR_SRC_ALPHA,
         VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_OP_MAX, 0xf},
        {1, VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_OP_MAX, VK_BLEND_FACTOR_SRC_ALPHA,
         VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_OP_MIN, 0xf},
    };
    DE_ASSERT(DE_LENGTH_OF_ARRAY(colorBlendAttachmentStates) == colorAttachmentCount);

    const uint32_t colorAttachmentLocations[]{3, 0, 2, 1};
    DE_ASSERT(DE_LENGTH_OF_ARRAY(colorAttachmentLocations) == colorAttachmentCount);

    VkRenderingAttachmentInfo colorAttachment{
        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,           // VkStructureType sType;
        nullptr,                                               // const void* pNext;
        VK_NULL_HANDLE,                                        // VkImageView imageView;
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,              // VkImageLayout imageLayout;
        VK_RESOLVE_MODE_NONE,                                  // VkResolveModeFlagBits resolveMode;
        VK_NULL_HANDLE,                                        // VkImageView resolveImageView;
        VK_IMAGE_LAYOUT_UNDEFINED,                             // VkImageLayout resolveImageLayout;
        VK_ATTACHMENT_LOAD_OP_CLEAR,                           // VkAttachmentLoadOp loadOp;
        VK_ATTACHMENT_STORE_OP_STORE,                          // VkAttachmentStoreOp storeOp;
        makeClearValueColor(tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f)) // VkClearValue clearValue;
    };
    VkImageMemoryBarrier imageMemoryBarrier =
        makeImageMemoryBarrier(0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_NULL_HANDLE, colorSRR);
    const VkDeviceSize outputBufferSize = (VkDeviceSize)m_renderSize * m_renderSize * tcu::getPixelSize(textureFormat);
    const VkBufferCreateInfo outputBufferInfo =
        makeBufferCreateInfo(outputBufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    // construct required containers
    std::vector<ImageWithMemorySp> images(colorAttachmentCount, ImageWithMemorySp());
    std::vector<VkImageViewSp> imageViews(colorAttachmentCount, VkImageViewSp());
    std::vector<VkFormat> colorImageFormats(colorAttachmentCount, imageFormat);
    std::vector<VkRenderingAttachmentInfo> colorAttachments(colorAttachmentCount, colorAttachment);
    std::vector<VkImageMemoryBarrier> colorImageBarriers(colorAttachmentCount, imageMemoryBarrier);
    std::vector<BufferWithMemorySp> outputBuffers(colorAttachmentCount, BufferWithMemorySp());

    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        // create images and image views for input attachments
        images[i]     = createImage(m_context, m_renderSize, imageFormat,
                                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        imageViews[i] = VkImageViewSp(new vk::Move<VkImageView>(
            makeImageView(vk, device, **images[i], VK_IMAGE_VIEW_TYPE_2D, imageFormat, colorSRR)));

        colorAttachments[i].imageView  = **imageViews[i];
        colorAttachments[i].clearValue = makeClearValueColor(clearValues[i]);
        colorImageBarriers[i].image    = **images[i];

        // create output buffers that will be used to get attachments data
        outputBuffers[i] = BufferWithMemorySp(
            new BufferWithMemory(vk, device, memAlloc, outputBufferInfo, MemoryRequirement::HostVisible));
    }

    const PipelineConstructionType pipelineType = m_groupParams->pipelineConstructionType;
    PipelineLayoutWrapper pipelineLayout(pipelineType, vk, device);
    ShaderWrapper vertShader(vk, device, m_context.getBinaryCollection().get("vert"));
    ShaderWrapper fragShader(vk, device, m_context.getBinaryCollection().get("frag"));

    // define empty VertexInputState, full screen quad will be generated in vertex shader
    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    // define ColorBlendState so that we can write to multiple color attachments
    VkPipelineColorBlendStateCreateInfo colorBlendStateCreateInfo = initVulkanStructure();
    colorBlendStateCreateInfo.attachmentCount                     = colorAttachmentCount;
    colorBlendStateCreateInfo.pAttachments                        = colorBlendAttachmentStates;

    VkRenderingAttachmentLocationInfoKHR renderingAttachmentLocations{
        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_LOCATION_INFO_KHR, nullptr, colorAttachmentCount,
        colorAttachmentLocations};
    VkPipelineRenderingCreateInfo renderingCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR,
                                                      nullptr,
                                                      0u,
                                                      colorAttachmentCount,
                                                      colorImageFormats.data(),
                                                      VK_FORMAT_UNDEFINED,
                                                      VK_FORMAT_UNDEFINED};

    GraphicsPipelineWrapper graphicsPipeline(vki, vk, physicalDevice, device, deviceExtensions, pipelineType);
    graphicsPipeline.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
        .setDefaultRasterizationState()
        .setDefaultDepthStencilState()
        .setDefaultMultisampleState()
        .setMonolithicPipelineLayout(pipelineLayout)
        .setupVertexInputState(&vertexInputState)
        .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, VK_NULL_HANDLE, 0u, vertShader, 0, {},
                                          {}, {}, 0, nullptr, &renderingCreateInfo)
        .setupFragmentShaderState(pipelineLayout, VK_NULL_HANDLE, 0u, fragShader)
        .setupFragmentOutputState(VK_NULL_HANDLE, 0u, &colorBlendStateCreateInfo, nullptr, VK_NULL_HANDLE, nullptr,
                                  &renderingAttachmentLocations)
        .buildPipeline();

    const auto renderingFlags = static_cast<VkRenderingFlags>(
        m_groupParams->useSecondaryCmdBuffer ? VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT : 0);

    VkRenderingInfo renderingInfo{
        VK_STRUCTURE_TYPE_RENDERING_INFO,
        nullptr,
        renderingFlags,          // VkRenderingFlags                        flags
        scissors[0],             // VkRect2D                                renderArea
        1u,                      // uint32_t                                layerCount
        0u,                      // uint32_t                                viewMask
        colorAttachmentCount,    // uint32_t                                colorAttachmentCount
        colorAttachments.data(), // const VkRenderingAttachmentInfo*        pColorAttachments
        nullptr,                 // const VkRenderingAttachmentInfo*        pDepthAttachment
        nullptr                  // const VkRenderingAttachmentInfo*        pStencilAttachment
    };

    const auto recordRenderPass = [&](VkCommandBuffer cmd)
    {
        graphicsPipeline.bind(cmd);
        vk.cmdDraw(cmd, 4u, 1u, 0u, 0u);
    };

    if (m_groupParams->useSecondaryCmdBuffer)
    {
        DE_ASSERT(!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass);

        VkRenderingAttachmentLocationInfo locationInfo = renderingAttachmentLocations;
        locationInfo.pNext                             = nullptr;

        const VkCommandBufferInheritanceRenderingInfo inheritanceRenderingInfo = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO,
            &locationInfo,
            0u,
            renderingInfo.viewMask,
            renderingCreateInfo.colorAttachmentCount,
            renderingCreateInfo.pColorAttachmentFormats,
            renderingCreateInfo.depthAttachmentFormat,
            renderingCreateInfo.stencilAttachmentFormat,
            VK_SAMPLE_COUNT_1_BIT,
        };

        const VkCommandBufferInheritanceInfo inheritanceInfo = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO,
            &inheritanceRenderingInfo,
            VK_NULL_HANDLE,
            0u,
            VK_NULL_HANDLE,
            VK_FALSE,
            0u,
            0u,
        };

        const VkCommandBufferBeginInfo beginInfo = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            nullptr,
            VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT,
            &inheritanceInfo,
        };

        vk.beginCommandBuffer(*secondaryCommandBuffer, &beginInfo);
        recordRenderPass(*secondaryCommandBuffer);
        endCommandBuffer(vk, *secondaryCommandBuffer);
    }

    // record primary command buffer
    beginCommandBuffer(vk, cmdBuffer);

    // transfer layout to color attachment optimal
    vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_NONE, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u, 0u, 0u,
                          0u, 0u, colorAttachmentCount, colorImageBarriers.data());

    vk.cmdBeginRendering(cmdBuffer, &renderingInfo);

    // remaping should affect to which attachments shader writes but not blend state
    vk.cmdSetRenderingAttachmentLocations(cmdBuffer, &renderingAttachmentLocations);

    if (m_groupParams->useSecondaryCmdBuffer)
        vk.cmdExecuteCommands(cmdBuffer, 1u, &secondaryCommandBuffer.get());
    else
        recordRenderPass(cmdBuffer);

    vk.cmdEndRendering(cmdBuffer);

    // transition colorbuffers layout to transfer source optimal
    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        colorImageBarriers[i].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        colorImageBarriers[i].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        colorImageBarriers[i].oldLayout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorImageBarriers[i].newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    }
    vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u,
                          0u, 0u, 0u, 0u, colorAttachmentCount, colorImageBarriers.data());

    // read back color images
    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
        vk.cmdCopyImageToBuffer(cmdBuffer, **images[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, **outputBuffers[i], 1u,
                                &copyRegion);

    endCommandBuffer(vk, cmdBuffer);
    submitCommandsAndWait(vk, device, queue, cmdBuffer);

    const tcu::Vec4 expectedLeftSideColors[]{
        {0.50f, 0.98f, 0.72f, 1.00f},
        {0.42f, 0.44f, 0.63f, 0.17f},
        {0.10f, 0.30f, 0.50f, 0.80f},
        {1.00f, 0.40f, 0.30f, 0.50f},
    };
    DE_ASSERT(DE_LENGTH_OF_ARRAY(expectedLeftSideColors) == colorAttachmentCount);

    bool testPassed(true);
    const tcu::Vec4 colorPrecision(0.05f);
    auto &log(m_context.getTestContext().getLog());

    // verify result
    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        bool colorIsCorrect = true;
        auto &allocation    = outputBuffers[i]->getAllocation();
        invalidateAlloc(vk, device, allocation);

        tcu::ConstPixelBufferAccess outputAccess(textureFormat, m_renderSize, m_renderSize, 1u,
                                                 allocation.getHostPtr());

        // check one fragment from the left side of image (after blending)
        tcu::Vec4 fragmentColorOnLeftSide = outputAccess.getPixel(i, i, 0);
        if (tcu::boolAny(
                tcu::greaterThan(tcu::absDiff(fragmentColorOnLeftSide, expectedLeftSideColors[i]), colorPrecision)))
            colorIsCorrect = false;

        // check one fragment from the right side of image (clear color should be there)
        tcu::Vec4 fragmentColorOnRightSide(outputAccess.getPixel(m_renderSize - 1 - i, m_renderSize - 1 - i, 0));
        if (tcu::boolAny(tcu::greaterThan(tcu::absDiff(fragmentColorOnRightSide, clearValues[i]), colorPrecision)))
            colorIsCorrect = false;

        if (!colorIsCorrect)
        {
            std::string imageName = std::string("Attachment") + std::to_string(i);
            log << tcu::TestLog::Image(imageName, imageName, outputAccess);
            testPassed = false;
        }
    }

    if (testPassed)
        return tcu::TestStatus::pass("Pass");

    return tcu::TestStatus::fail("Fail");
}

class MappingWithGraphicsPipelineLibraryTestInstance : public vkt::TestInstance
{
public:
    MappingWithGraphicsPipelineLibraryTestInstance(Context &context, const TestType testType,
                                                   const SharedGroupParams groupParams);
    ~MappingWithGraphicsPipelineLibraryTestInstance() = default;

    tcu::TestStatus iterate(void) override;

protected:
    const SharedGroupParams m_groupParams;
};

MappingWithGraphicsPipelineLibraryTestInstance::MappingWithGraphicsPipelineLibraryTestInstance(
    Context &context, const TestType testType, const SharedGroupParams groupParams)
    : vkt::TestInstance(context)
    , m_groupParams(groupParams)
{
    DE_UNREF(testType);
}

tcu::TestStatus MappingWithGraphicsPipelineLibraryTestInstance::iterate()
{
    // test using GPL and only providing valid formats in VkPipelineRenderingCreateInfo to the fragment output interface

    const auto &vk       = m_context.getDeviceInterface();
    const auto device    = m_context.getDevice();
    Allocator &allocator = m_context.getDefaultAllocator();

    const auto imageSize   = 8u;
    const auto colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    const auto inputFormat = VK_FORMAT_B8G8R8A8_UNORM;
    const auto extent      = makeExtent3D(imageSize, imageSize, 1u);
    const auto isrr        = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);

    const uint32_t inputsCount = 3;
    VkClearColorValue inputColors[inputsCount]{
        {{0.0f, 0.0f, 0.0f, 1.0}}, {{1.0f, 0.0f, 0.0f, 0.0}}, {{1.0f, 1.0f, 0.0f, 0.0}}};

    // create color attachment
    const VkImageUsageFlags colorImageUsage(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    ImageWithBuffer colorImageWithBuffer(vk, device, allocator, extent, colorFormat, colorImageUsage, VK_IMAGE_TYPE_2D,
                                         isrr, 1u);
    auto colorImageView =
        makeImageView(vk, device, colorImageWithBuffer.getImage(), VK_IMAGE_VIEW_TYPE_2D, colorFormat, isrr);

    // create input attachments
    VkImageCreateInfo inputImageCreateInfo = initVulkanStructure();
    inputImageCreateInfo.imageType         = VK_IMAGE_TYPE_2D;
    inputImageCreateInfo.format            = inputFormat;
    inputImageCreateInfo.extent            = extent;
    inputImageCreateInfo.mipLevels         = 1u;
    inputImageCreateInfo.arrayLayers       = 1u;
    inputImageCreateInfo.samples           = VK_SAMPLE_COUNT_1_BIT;
    inputImageCreateInfo.usage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ImageWithMemory inputImagesWithMemory[]{{vk, device, allocator, inputImageCreateInfo, MemoryRequirement::Any},
                                            {vk, device, allocator, inputImageCreateInfo, MemoryRequirement::Any},
                                            {vk, device, allocator, inputImageCreateInfo, MemoryRequirement::Any}};
    Move<VkImageView> inputImageViews[]{
        makeImageView(vk, device, *inputImagesWithMemory[0], VK_IMAGE_VIEW_TYPE_2D, inputFormat, isrr),
        makeImageView(vk, device, *inputImagesWithMemory[1], VK_IMAGE_VIEW_TYPE_2D, inputFormat, isrr),
        makeImageView(vk, device, *inputImagesWithMemory[2], VK_IMAGE_VIEW_TYPE_2D, inputFormat, isrr),
    };

    // setup descriptor set
    const auto descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
    Move<VkDescriptorPool> descriptorPool =
        DescriptorPoolBuilder()
            .addType(descriptorType, inputsCount)
            .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1);
    DescriptorSetLayoutBuilder descriptorSetLayoutBuilder;
    for (uint32_t i = 0; i < inputsCount; ++i)
        descriptorSetLayoutBuilder.addSingleBinding(descriptorType, VK_SHADER_STAGE_FRAGMENT_BIT);
    Move<VkDescriptorSetLayout> descriptorSetLayout = descriptorSetLayoutBuilder.build(vk, device);
    Move<VkDescriptorSet> descriptorSet = makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayout);
    DescriptorSetUpdateBuilder descriptorSetUpdateBuilder;
    auto di = makeDescriptorImageInfo(VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL);
    for (uint32_t i = 0; i < inputsCount; ++i)
    {
        di.imageView = *inputImageViews[i];
        descriptorSetUpdateBuilder.writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(i),
                                               descriptorType, &di);
    }
    descriptorSetUpdateBuilder.update(vk, device);

    const auto pipelineLayout(makePipelineLayout(vk, device, *descriptorSetLayout));

    // fill structures that are needed for pipeline creation
    const VkPipelineVertexInputStateCreateInfo vertexInputStateInfo = initVulkanStructure();
    VkPipelineInputAssemblyStateCreateInfo inputAssemblyStateInfo   = initVulkanStructure();
    inputAssemblyStateInfo.topology                                 = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;

    const VkPipelineRasterizationStateCreateInfo rasterizationStateInfo = initVulkanStructure();
    const auto viewport                                                 = makeViewport(extent);
    const auto scissor                                                  = makeRect2D(extent);
    VkPipelineViewportStateCreateInfo viewportStateInfo                 = initVulkanStructure();
    viewportStateInfo.viewportCount                                     = 1u;
    viewportStateInfo.pViewports                                        = &viewport;
    viewportStateInfo.scissorCount                                      = 1u;
    viewportStateInfo.pScissors                                         = &scissor;

    VkPipelineMultisampleStateCreateInfo multisampleStateInfo         = initVulkanStructure();
    multisampleStateInfo.rasterizationSamples                         = VK_SAMPLE_COUNT_1_BIT;
    const VkPipelineDepthStencilStateCreateInfo depthStencilStateInfo = initVulkanStructure();
    const VkPipelineTessellationStateCreateInfo tessellationStateInfo = initVulkanStructure();

    VkPipelineColorBlendAttachmentState colorBlendAttachmentState = {};
    std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachmentStates(1 + inputsCount,
                                                                                colorBlendAttachmentState);
    // render to last attachment
    colorBlendAttachmentStates[inputsCount].colorWriteMask = 0xFu;

    VkPipelineColorBlendStateCreateInfo colorBlendStateInfo = initVulkanStructure();
    colorBlendStateInfo.attachmentCount                     = 1 + inputsCount;
    colorBlendStateInfo.pAttachments                        = colorBlendAttachmentStates.data();

    auto &bc(m_context.getBinaryCollection());
    const auto vertModule(createShaderModule(vk, device, bc.get("vert")));
    const auto fragModule(createShaderModule(vk, device, bc.get("frag")));
    VkPipelineShaderStageCreateInfo stages[]{
        makePipelineShaderStageCreateInfo(VK_SHADER_STAGE_VERTEX_BIT, *vertModule),
        makePipelineShaderStageCreateInfo(VK_SHADER_STAGE_FRAGMENT_BIT, *fragModule)};

    // provide 0 formats in VkPipelineRenderingCreateInfo for shader stages in the pipeline libraries
    const std::vector<VkFormat> undefinedColorFormats(1 + inputsCount, VK_FORMAT_UNDEFINED);
    VkPipelineRenderingCreateInfo renderingCreateInfo = initVulkanStructure();
    renderingCreateInfo.colorAttachmentCount          = 1 + inputsCount;
    renderingCreateInfo.pColorAttachmentFormats       = undefinedColorFormats.data();

    // create all shader pipeline part
    VkGraphicsPipelineLibraryCreateInfoEXT shdersLibraryInfo = initVulkanStructure(&renderingCreateInfo);
    shdersLibraryInfo.flags = VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT |
                              VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT |
                              VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT;
    VkGraphicsPipelineCreateInfo shadersPipelineInfo = initVulkanStructure(&shdersLibraryInfo);
    shadersPipelineInfo.flags                        = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
    shadersPipelineInfo.layout                       = *pipelineLayout;
    shadersPipelineInfo.pVertexInputState            = &vertexInputStateInfo;
    shadersPipelineInfo.pInputAssemblyState          = &inputAssemblyStateInfo;
    shadersPipelineInfo.pViewportState               = &viewportStateInfo;
    shadersPipelineInfo.pRasterizationState          = &rasterizationStateInfo;
    shadersPipelineInfo.pTessellationState           = &tessellationStateInfo;
    shadersPipelineInfo.pMultisampleState            = &multisampleStateInfo;
    shadersPipelineInfo.pDepthStencilState           = &depthStencilStateInfo;
    shadersPipelineInfo.pColorBlendState             = &colorBlendStateInfo;
    shadersPipelineInfo.stageCount                   = 2u;
    shadersPipelineInfo.pStages                      = stages;
    auto shadersPipelinePart = createGraphicsPipeline(vk, device, VK_NULL_HANDLE, &shadersPipelineInfo);

    // provide valid formats in VkPipelineRenderingCreateInfo for fragment output library
    std::vector<VkFormat> attachmentFormats(1 + inputsCount, inputFormat);
    attachmentFormats[inputsCount]              = colorFormat;
    renderingCreateInfo.pColorAttachmentFormats = attachmentFormats.data();

    // create fragment output part
    VkGraphicsPipelineLibraryCreateInfoEXT fragOutLibInfo = initVulkanStructure(&renderingCreateInfo);
    fragOutLibInfo.flags                             = VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT;
    VkGraphicsPipelineCreateInfo fragOutPipelineInfo = initVulkanStructure(&fragOutLibInfo);
    fragOutPipelineInfo.flags                        = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
    fragOutPipelineInfo.layout                       = *pipelineLayout;
    fragOutPipelineInfo.pMultisampleState            = &multisampleStateInfo;
    fragOutPipelineInfo.pColorBlendState             = &colorBlendStateInfo;
    auto fragmentOutPipelinePart = createGraphicsPipeline(vk, device, VK_NULL_HANDLE, &fragOutPipelineInfo);

    // merge pipelines
    const VkPipeline libraryHandles[]{
        *shadersPipelinePart,
        *fragmentOutPipelinePart,
    };
    VkPipelineLibraryCreateInfoKHR linkedPipelineLibraryInfo = initVulkanStructure();
    linkedPipelineLibraryInfo.libraryCount                   = 2u;
    linkedPipelineLibraryInfo.pLibraries                     = libraryHandles;
    VkGraphicsPipelineCreateInfo linkedPipelineInfo          = initVulkanStructure(&linkedPipelineLibraryInfo);
    linkedPipelineInfo.layout                                = *pipelineLayout;
    const auto pipeline = createGraphicsPipeline(vk, device, VK_NULL_HANDLE, &linkedPipelineInfo);

    const auto initialColorBarrier(makeImageMemoryBarrier(0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                                          colorImageWithBuffer.getImage(), isrr));
    std::vector<VkImageMemoryBarrier> initialInputBarriers(inputsCount, initialColorBarrier);
    for (uint32_t i = 0; i < inputsCount; ++i)
    {
        auto &b         = initialInputBarriers[i];
        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.image         = *inputImagesWithMemory[i];
    }
    const auto afterClearBarrier(makeMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT));
    const auto beforeCopyBarrier(makeMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT));

    const auto srl(makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u));
    const auto copyRegion(makeBufferImageCopy(extent, srl));

    VkRenderingAttachmentInfo colorAttachment = initVulkanStructure();
    colorAttachment.imageView                 = *colorImageView;
    colorAttachment.imageLayout               = VK_IMAGE_LAYOUT_GENERAL;
    colorAttachment.loadOp                    = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.clearValue                = makeClearValueColorF32(0.0f, 0.0f, 1.0f, 0.0f);

    std::vector<VkRenderingAttachmentInfo> attachments(1 + inputsCount, colorAttachment);
    for (uint32_t i = 0; i < inputsCount; ++i)
    {
        auto &input     = attachments[i];
        input.loadOp    = VK_ATTACHMENT_LOAD_OP_LOAD;
        input.imageView = *inputImageViews[i];
    }

    VkRenderingInfo renderingInfo = initVulkanStructure();
    renderingInfo.flags =
        (m_groupParams->useSecondaryCmdBuffer ? VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT : 0);
    renderingInfo.renderArea           = scissor;
    renderingInfo.layerCount           = 1u;
    renderingInfo.colorAttachmentCount = (uint32_t)attachments.size();
    renderingInfo.pColorAttachments    = attachments.data();

    uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const auto cmdPool(
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex));
    const auto cmdBuffer(allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));
    Move<VkCommandBuffer> secondaryCommandBuffer;
    if (m_groupParams->useSecondaryCmdBuffer)
        secondaryCommandBuffer = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);

    const auto recordRenderPass = [&](VkCommandBuffer cmd)
    {
        vk.cmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);
        vk.cmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipelineLayout, 0u, 1, &*descriptorSet, 0u,
                                 nullptr);
        vk.cmdDraw(cmd, 4u, 1u, 0u, 0u);
    };

    if (m_groupParams->useSecondaryCmdBuffer)
    {
        DE_ASSERT(!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass);

        const VkCommandBufferInheritanceRenderingInfo inheritanceRenderingInfo = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO,
            nullptr,
            0u,
            renderingInfo.viewMask,
            renderingCreateInfo.colorAttachmentCount,
            renderingCreateInfo.pColorAttachmentFormats,
            renderingCreateInfo.depthAttachmentFormat,
            renderingCreateInfo.stencilAttachmentFormat,
            multisampleStateInfo.rasterizationSamples,
        };

        const VkCommandBufferInheritanceInfo inheritanceInfo = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO,
            &inheritanceRenderingInfo,
            VK_NULL_HANDLE,
            0u,
            VK_NULL_HANDLE,
            VK_FALSE,
            0u,
            0u,
        };

        const VkCommandBufferBeginInfo beginInfo = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            nullptr,
            VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT,
            &inheritanceInfo,
        };

        vk.beginCommandBuffer(*secondaryCommandBuffer, &beginInfo);
        recordRenderPass(*secondaryCommandBuffer);
        endCommandBuffer(vk, *secondaryCommandBuffer);
    }

    beginCommandBuffer(vk, *cmdBuffer);

    // transition layout of image used as color attachment
    vk.cmdPipelineBarrier(*cmdBuffer, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u, 0, 0, 0, 0, 1,
                          &initialColorBarrier);

    // transition layout of images used as input attachments
    vk.cmdPipelineBarrier(*cmdBuffer, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0, 0, 0, 0, inputsCount,
                          initialInputBarriers.data());

    // clear input attachments
    for (uint32_t i = 0; i < inputsCount; ++i)
        vk.cmdClearColorImage(*cmdBuffer, *inputImagesWithMemory[i], VK_IMAGE_LAYOUT_GENERAL, &inputColors[i], 1u,
                              &isrr);

    // wait for clears before loading inputs
    vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, 0u, 1u,
                          &afterClearBarrier, 0, 0, 0, 0);

    // render full screen quad
    vk.cmdBeginRendering(*cmdBuffer, &renderingInfo);
    if (m_groupParams->useSecondaryCmdBuffer)
        vk.cmdExecuteCommands(*cmdBuffer, 1u, &secondaryCommandBuffer.get());
    else
        recordRenderPass(*cmdBuffer);
    vk.cmdEndRendering(*cmdBuffer);

    vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 1,
                          &beforeCopyBarrier, 0, 0, 0, 0);
    vk.cmdCopyImageToBuffer(*cmdBuffer, colorImageWithBuffer.getImage(), VK_IMAGE_LAYOUT_GENERAL,
                            colorImageWithBuffer.getBuffer(), 1u, &copyRegion);

    endCommandBuffer(vk, *cmdBuffer);

    submitCommandsAndWait(vk, device, m_context.getUniversalQueue(), *cmdBuffer);
    const auto &bufferAllocation = colorImageWithBuffer.getBufferAllocation();
    invalidateAlloc(vk, device, bufferAllocation);

    // check just one fragment - at location (1,1) - expect color (1,1,0,1) while clear color was (0,0,1,0)
    uint8_t *bufferPtr = static_cast<uint8_t *>(bufferAllocation.getHostPtr());
    uint8_t *fragment  = bufferPtr + 4 * imageSize + 4;
    if ((fragment[0] > 253) && (fragment[1] > 253) && (fragment[2] < 2) && (fragment[3] > 253))
        return tcu::TestStatus::pass("Pass");

    tcu::PixelBufferAccess resultAccess(mapVkFormat(colorFormat), imageSize, imageSize, 1, bufferPtr);
    m_context.getTestContext().getLog() << tcu::TestLog::ImageSet("Result", "")
                                        << tcu::TestLog::Image("Output", "", resultAccess) << tcu::TestLog::EndImageSet;

    return tcu::TestStatus::fail("Fail");
}

class MappingWithShaderObjectOrSingleAttachmentTestInstance : public vkt::TestInstance
{
public:
    MappingWithShaderObjectOrSingleAttachmentTestInstance(Context &context, const TestType testType,
                                                          const SharedGroupParams groupParams);
    ~MappingWithShaderObjectOrSingleAttachmentTestInstance() = default;

protected:
    tcu::TestStatus iterate(void) override;
    const SharedGroupParams m_groupParams;
    const TestType m_testType;
};

MappingWithShaderObjectOrSingleAttachmentTestInstance::MappingWithShaderObjectOrSingleAttachmentTestInstance(
    Context &context, const TestType testType, const SharedGroupParams groupParams)
    : vkt::TestInstance(context)
    , m_groupParams(groupParams)
    , m_testType(testType)
{
    DE_UNREF(testType);
}

tcu::TestStatus MappingWithShaderObjectOrSingleAttachmentTestInstance::iterate()
{
    const auto &vki              = m_context.getInstanceInterface();
    const auto &vk               = m_context.getDeviceInterface();
    const auto device            = m_context.getDevice();
    const auto physicalDevice    = m_context.getPhysicalDevice();
    const auto &deviceExtensions = m_context.getDeviceExtensions();
    Allocator &allocator         = m_context.getDefaultAllocator();

    const auto imageSize(8u);
    const auto maxImageCount = 3u;
    const auto imageCount(isRemapSingle(m_testType) ? 1u : maxImageCount);
    const auto colorFormat(VK_FORMAT_R8G8B8A8_UNORM);
    const auto drawWidth(imageSize / 4);
    const auto extent(makeExtent3D(imageSize, imageSize, 1u));
    const auto srl(makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, imageCount));
    const auto copyRegion(makeBufferImageCopy(extent, srl));
    const auto isrrFull(makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, imageCount));

    // create color attachment with four layers
    const VkImageUsageFlags colorImageUsage(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    ImageWithBuffer imageWithBuffer(vk, device, allocator, extent, colorFormat, colorImageUsage, VK_IMAGE_TYPE_2D,
                                    isrrFull, 4u);

    VkImageSubresourceRange isrr[maxImageCount];
    Move<VkImageView> imageViews[maxImageCount];
    for (uint32_t i = 0u; i < imageCount; i++)
    {
        isrr[i] = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, i, 1u);
        imageViews[i] =
            makeImageView(vk, device, imageWithBuffer.getImage(), VK_IMAGE_VIEW_TYPE_2D, colorFormat, isrr[i]);
    }

    uint32_t colorAttachmentLocations[][3]{{2, 0, 1}, {0, 1, 2}, {1, 2, 0}};
    VkRenderingAttachmentLocationInfoKHR renderingAttachmentLocations = initVulkanStructure();
    renderingAttachmentLocations.colorAttachmentCount                 = imageCount;
    renderingAttachmentLocations.pColorAttachmentLocations            = colorAttachmentLocations[0];

    // use GraphicsPipelineWrapper for shader object
    PipelineConstructionType pipelineType = getRemapSingleConstructionType(m_testType);
    const std::vector<VkViewport> viewport{makeViewport(imageSize, imageSize)};
    const std::vector<VkRect2D> scissor{makeRect2D(drawWidth, 0, drawWidth, imageSize)};
    const std::vector<VkRect2D> emptyScissorList;

    VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();
    VkPipelineColorBlendAttachmentState colorBlendState   = {};
    colorBlendState.colorWriteMask                        = 0xf;
    const std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachmentStates(imageCount, colorBlendState);
    VkPipelineColorBlendStateCreateInfo colorBlendStateCreateInfo = initVulkanStructure();
    colorBlendStateCreateInfo.attachmentCount                     = imageCount;
    colorBlendStateCreateInfo.pAttachments                        = colorBlendAttachmentStates.data();

    const std::vector<VkFormat> colorFormats(imageCount, colorFormat);
    VkPipelineRenderingCreateInfo renderingCreateInfo = initVulkanStructure();
    renderingCreateInfo.colorAttachmentCount          = imageCount;
    renderingCreateInfo.pColorAttachmentFormats       = colorFormats.data();

    auto &bc(m_context.getBinaryCollection());
    ShaderWrapper vertShader(vk, device, bc.get("vert"));
    ShaderWrapper fragShader(vk, device, bc.get("frag"));
    PipelineLayoutWrapper pipelineLayout(pipelineType, vk, device);

    const std::vector<VkDynamicState> dynamicStates{VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT};
    const VkPipelineDynamicStateCreateInfo dynamicStateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        nullptr,
        0u,
        de::sizeU32(dynamicStates),
        de::dataOrNull(dynamicStates),
    };

    using GraphicsPipelineWrapperPtr = std::unique_ptr<GraphicsPipelineWrapper>;
    std::vector<GraphicsPipelineWrapperPtr> pipelines;

    // With ESO we can remap at any moment and keep using the same shaders. Without it, pipeline attachment locations
    // must match the locations specified with vkCmdSetRenderingAttachmentLocations, so we need different pipelines.
    const bool isESO                                 = isConstructionTypeShaderObject(pipelineType);
    const auto pipelineCount                         = (isESO ? 1u : 3u);
    const auto pPipelineRenderingAttachmentLocations = (isESO ? nullptr : &renderingAttachmentLocations);

    for (uint32_t i = 0u; i < pipelineCount; ++i)
    {
        pipelines.emplace_back(
            new GraphicsPipelineWrapper(vki, vk, physicalDevice, device, deviceExtensions, pipelineType));
        auto &pipelineWrapper = *pipelines.back();

        renderingAttachmentLocations.pColorAttachmentLocations = colorAttachmentLocations[i];

        pipelineWrapper.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
            .setDefaultRasterizationState()
            .setDefaultDepthStencilState()
            .setDefaultMultisampleState()
            .setMonolithicPipelineLayout(pipelineLayout)
            .setDynamicState(&dynamicStateInfo)
            .setDefaultScissorsCount(0u)
            .setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(viewport, emptyScissorList, pipelineLayout, VK_NULL_HANDLE, 0u,
                                              vertShader, 0, {}, {}, {}, 0, nullptr, &renderingCreateInfo)
            .setupFragmentShaderState(pipelineLayout, VK_NULL_HANDLE, 0u, fragShader)
            .setupFragmentOutputState(VK_NULL_HANDLE, 0u, &colorBlendStateCreateInfo, nullptr, VK_NULL_HANDLE, nullptr,
                                      pPipelineRenderingAttachmentLocations)
            .buildPipeline();
    }

    const auto initialColorBarrier(makeImageMemoryBarrier(0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                                          imageWithBuffer.getImage(), isrrFull));
    const auto beforeCopyBarrier(makeMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT));

    VkRenderingAttachmentInfo colorAttachment = initVulkanStructure();
    colorAttachment.imageLayout               = VK_IMAGE_LAYOUT_GENERAL;
    colorAttachment.loadOp                    = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.clearValue                = makeClearValueColorF32(1.0f, 1.0f, 1.0f, 1.0f);

    std::vector<VkRenderingAttachmentInfo> attachments(imageCount, colorAttachment);
    for (uint32_t i = 0; i < imageCount; ++i)
        attachments[i].imageView = *imageViews[i];

    VkRenderingInfo renderingInfo = initVulkanStructure();
    renderingInfo.flags =
        (m_groupParams->useSecondaryCmdBuffer ? VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT : 0);
    renderingInfo.renderArea           = makeRect2D(imageSize, imageSize);
    renderingInfo.layerCount           = 1u;
    renderingInfo.colorAttachmentCount = (uint32_t)attachments.size();
    renderingInfo.pColorAttachments    = attachments.data();

    uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const auto cmdPool(
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex));
    const auto cmdBuffer(allocateCommandBuffer(vk, device, *cmdPool, vk::VK_COMMAND_BUFFER_LEVEL_PRIMARY));
    Move<VkCommandBuffer> secondaryCommandBuffer[3];
    if (m_groupParams->useSecondaryCmdBuffer)
    {
        for (size_t i = 0u; i < de::arrayLength(secondaryCommandBuffer); ++i)
            secondaryCommandBuffer[i] = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);
    }

    VkRect2D localScissor[3];
    localScissor[0] = scissor.front();
    localScissor[1] = makeRect2D(2 * drawWidth, 0, drawWidth, imageSize);
    localScissor[2] = localScissor[1];
    localScissor[2].offset.x += drawWidth;

    const auto recordRenderPass = [&](VkCommandBuffer cmd, uint32_t index)
    {
        // When using multiple pipelines, we need to bound each one for the proper render pass.
        // If using only one, we can bind it only on the first call, except when using secondaries.
        if (de::sizeU32(pipelines) > index)
            pipelines.at(index)->bind(cmd); // Bind pipeline on the first call, and *maybe* in subsequent calls.
        else if (m_groupParams->useSecondaryCmdBuffer)
            pipelines.front()->bind(cmd); // Bind single pipeline on subsequent calls for secondaries.
        vk.cmdSetScissorWithCount(cmd, 1u, &localScissor[index]);
        vk.cmdDraw(cmd, 4u, 1u, 0u, 0u);
    };

    if (m_groupParams->useSecondaryCmdBuffer)
    {
        DE_ASSERT(!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass);

        for (size_t i = 0u; i < de::arrayLength(secondaryCommandBuffer); ++i)
        {
            renderingAttachmentLocations.pNext                     = nullptr;
            renderingAttachmentLocations.pColorAttachmentLocations = colorAttachmentLocations[i];

            const VkCommandBufferInheritanceRenderingInfo inheritanceRenderingInfo = {
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO,
                &renderingAttachmentLocations,
                0u,
                renderingInfo.viewMask,
                renderingCreateInfo.colorAttachmentCount,
                renderingCreateInfo.pColorAttachmentFormats,
                renderingCreateInfo.depthAttachmentFormat,
                renderingCreateInfo.stencilAttachmentFormat,
                VK_SAMPLE_COUNT_1_BIT,
            };

            const VkCommandBufferInheritanceInfo inheritanceInfo = {
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO,
                &inheritanceRenderingInfo,
                VK_NULL_HANDLE,
                0u,
                VK_NULL_HANDLE,
                VK_FALSE,
                0u,
                0u,
            };

            const VkCommandBufferBeginInfo beginInfo = {
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                nullptr,
                VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT,
                &inheritanceInfo,
            };

            const auto cmd = secondaryCommandBuffer[i].get();
            vk.beginCommandBuffer(cmd, &beginInfo);
            recordRenderPass(cmd, static_cast<uint32_t>(i));
            endCommandBuffer(vk, cmd);
        }
    }

    beginCommandBuffer(vk, *cmdBuffer);

    // transition layout of image to general
    vk.cmdPipelineBarrier(*cmdBuffer, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u, 0, 0, 0, 0, 1,
                          &initialColorBarrier);

    // render fullscreen quad three times but use scissor to limit it to fragment of framebuffer
    vk.cmdBeginRendering(*cmdBuffer, &renderingInfo);

    for (uint32_t drawIndex = 0u; drawIndex < 3u; ++drawIndex)
    {
        renderingAttachmentLocations.pNext                     = nullptr;
        renderingAttachmentLocations.pColorAttachmentLocations = colorAttachmentLocations[drawIndex];
        vk.cmdSetRenderingAttachmentLocations(*cmdBuffer, &renderingAttachmentLocations);

        if (m_groupParams->useSecondaryCmdBuffer)
            vk.cmdExecuteCommands(*cmdBuffer, 1u, &secondaryCommandBuffer[drawIndex].get());
        else
            recordRenderPass(*cmdBuffer, drawIndex);
    }

    vk.cmdEndRendering(*cmdBuffer);

    vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 1,
                          &beforeCopyBarrier, 0, 0, 0, 0);
    vk.cmdCopyImageToBuffer(*cmdBuffer, imageWithBuffer.getImage(), VK_IMAGE_LAYOUT_GENERAL,
                            imageWithBuffer.getBuffer(), 1u, &copyRegion);

    endCommandBuffer(vk, *cmdBuffer);

    submitCommandsAndWait(vk, device, m_context.getUniversalQueue(), *cmdBuffer);
    const auto &bufferAllocation = imageWithBuffer.getBufferAllocation();
    invalidateAlloc(vk, device, bufferAllocation);

    // verify attachments
    bool testPassed = true;
    uint8_t colors[][4]{
        {255, 255, 255, 255}, // white, clear color, used always in first column
        {255, 0, 255, 255},   // pink, order of this and following colors is same as in shader
        {255, 255, 0, 255},   // yellow
        {0, 255, 255, 255}    // teal
    };
    uint8_t *bufferPtr = static_cast<uint8_t *>(bufferAllocation.getHostPtr());
    for (uint32_t imageIndex = 0; imageIndex < imageCount; ++imageIndex)
    {
        uint8_t *fragment = bufferPtr + imageIndex * imageSize * imageSize * 4;

        // check just first row from each image
        for (uint32_t fragmentIndex = 0; fragmentIndex < imageSize; ++fragmentIndex)
        {
            uint32_t quarterIndex = fragmentIndex / drawWidth;
            uint32_t colorIndex   = 0;
            if (quarterIndex > 0)
                colorIndex = colorAttachmentLocations[imageIndex][quarterIndex - 1] + 1;

            testPassed = (std::memcmp(fragment, colors[colorIndex], 4) == 0);
            if (!testPassed)
                break;

            // move to next fragment
            fragment += 4;
        }
        if (!testPassed)
            break;
    }

    if (!testPassed)
    {
        auto &log = m_context.getTestContext().getLog();
        log << tcu::TestLog::ImageSet("Result", "");
        for (uint32_t i = 0; i < imageCount; ++i)
        {
            tcu::PixelBufferAccess resultAccess(mapVkFormat(colorFormat), imageSize, imageSize, 1,
                                                bufferPtr + i * 4 * imageSize * imageSize);
            log << tcu::TestLog::Image("Image " + std::to_string(i), "", resultAccess);
        }
        log << tcu::TestLog::EndImageSet;

        TCU_FAIL("Fail");
    }

    return tcu::TestStatus::pass("Pass");
}

class FeedbackLoopTestInstance : public vkt::TestInstance
{
public:
    FeedbackLoopTestInstance(Context &context, const TestType testType, const SharedGroupParams groupParams);
    ~FeedbackLoopTestInstance() = default;

protected:
    tcu::TestStatus iterate(void) override;

private:
    const SharedGroupParams m_groupParams;
    const TestType m_testType;
};

FeedbackLoopTestInstance::FeedbackLoopTestInstance(Context &context, const TestType testType,
                                                   const SharedGroupParams groupParams)
    : vkt::TestInstance(context)
    , m_groupParams(groupParams)
    , m_testType(testType)
{
}

tcu::TestStatus FeedbackLoopTestInstance::iterate()
{
    const auto &vki                 = m_context.getInstanceInterface();
    const DeviceInterface &vk       = m_context.getDeviceInterface();
    const VkDevice device           = m_context.getDevice();
    const auto physicalDevice       = m_context.getPhysicalDevice();
    const auto &deviceExtensions    = m_context.getDeviceExtensions();
    Allocator &alloc                = m_context.getDefaultAllocator();
    VkQueue queue                   = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkFormat imageFormat      = VK_FORMAT_R8G8B8A8_UNORM;
    const uint32_t imageSize        = 1024; // 1024 size is required to trigger delta color compression
    const auto extent               = makeExtent3D(imageSize, imageSize, 1u);
    const bool isMsaaTest           = m_testType == TestType::FEEDBACK_LOOP_MSAA;
    const auto msaaSamples          = isMsaaTest ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;

    const PipelineConstructionType pipelineType = m_testType != TestType::FEEDBACK_LOOP_ESO ?
                                                      m_groupParams->pipelineConstructionType :
                                                      PIPELINE_CONSTRUCTION_TYPE_SHADER_OBJECT_UNLINKED_BINARY;

    const VkImageSubresourceRange srr = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const VkImageSubresourceLayers sl = makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const std::vector<VkBufferImageCopy> copyRegions(1u, makeBufferImageCopy(extent, sl));

    // generate noize that will be used as input attachment
    de::Random rnd(1234);
    std::vector<uint8_t> proceduralData(imageSize * imageSize * 4);
    for (auto &pd : proceduralData)
    {
        pd = rnd.getUint8();
        // make sure there is no 0.5 in shader so we have easier verification;
        // if v is too close to 127 then just substract 50 from it
        pd = uint8_t(pd - 50 * ((pd > 125) && (pd < 129)));
    }

    VkImageCreateInfo imageCreateInfo = initVulkanStructure();
    imageCreateInfo.imageType         = VK_IMAGE_TYPE_2D;
    imageCreateInfo.format            = imageFormat;
    imageCreateInfo.extent            = extent;
    imageCreateInfo.mipLevels         = 1u;
    imageCreateInfo.arrayLayers       = 1u;
    imageCreateInfo.samples           = VK_SAMPLE_COUNT_1_BIT;
    imageCreateInfo.usage             = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT |
                            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ImageWithMemory imageWithMemory(vk, device, alloc, imageCreateInfo, MemoryRequirement::Any);
    auto imageView = makeImageView(vk, device, *imageWithMemory, VK_IMAGE_VIEW_TYPE_2D, imageFormat, srr);

    std::unique_ptr<ImageWithMemory> msaaImageWithMemory;
    Move<VkImageView> msaaImageView;
    if (isMsaaTest)
    {
        imageCreateInfo.samples = msaaSamples;
        msaaImageWithMemory.reset(new ImageWithMemory(vk, device, alloc, imageCreateInfo, MemoryRequirement::Any));
        msaaImageView = makeImageView(vk, device, **msaaImageWithMemory, VK_IMAGE_VIEW_TYPE_2D, imageFormat, srr);
    }

    const auto bufferSize = imageSize * imageSize * 4;
    const auto bufferCreateInfo =
        makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    BufferWithMemory bufferWithMemory(vk, device, alloc, bufferCreateInfo, MemoryRequirement::HostVisible);
    auto &allocation = bufferWithMemory.getAllocation();
    void *inputData  = allocation.getHostPtr();
    std::memcpy(inputData, proceduralData.data(), de::dataSize(proceduralData));
    flushAlloc(vk, device, allocation);

    auto commandPool   = createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queueFamilyIndex);
    auto commandBuffer = allocateCommandBuffer(vk, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    auto cmdBuffer     = *commandBuffer;
    Move<VkCommandBuffer> secondaryCommandBuffer;
    if (m_groupParams->useSecondaryCmdBuffer)
        secondaryCommandBuffer = allocateCommandBuffer(vk, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);

    const std::vector<VkViewport> viewports{makeViewport(imageSize, imageSize)};
    const std::vector<VkRect2D> scissors{makeRect2D(imageSize, imageSize)};

    // setup descriptor set with single input attachment
    auto msaaInitDescriptorPool = DescriptorPoolBuilder()
                                      .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1)
                                      .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1);
    auto descriptorPool = DescriptorPoolBuilder()
                              .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1)
                              .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1);
    auto msaaInitDescriptorSetLayout =
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(vk, device);
    auto descriptorSetLayout = DescriptorSetLayoutBuilder()
                                   .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
                                   .build(vk, device);
    auto msaaInitDescriptorSet = makeDescriptorSet(vk, device, *msaaInitDescriptorPool, *msaaInitDescriptorSetLayout);
    auto descriptorSet         = makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayout);
    auto di =
        makeDescriptorImageInfo(VK_NULL_HANDLE, isMsaaTest ? *msaaImageView : *imageView, VK_IMAGE_LAYOUT_GENERAL);
    auto db = makeDescriptorBufferInfo(*bufferWithMemory, 0u, VK_WHOLE_SIZE);
    DescriptorSetUpdateBuilder()
        .writeSingle(*msaaInitDescriptorSet, DescriptorSetUpdateBuilder::Location::binding(0),
                     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &db)
        .update(vk, device);
    DescriptorSetUpdateBuilder()
        .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0),
                     VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &di)
        .update(vk, device);

    PipelineLayoutWrapper msaaInitPipelineLayout(pipelineType, vk, device, *msaaInitDescriptorSetLayout);
    PipelineLayoutWrapper pipelineLayout(pipelineType, vk, device, *descriptorSetLayout);
    auto &bc = m_context.getBinaryCollection();
    ShaderWrapper vertShader(vk, device, bc.get("vert"));
    ShaderWrapper fragShader(vk, device, bc.get("frag"));

    // define empty VertexInputState, full screen quad will be generated in vertex shader
    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    VkPipelineColorBlendAttachmentState colorBlendAttachmentState = {};
    colorBlendAttachmentState.colorWriteMask                      = 0xf;
    VkPipelineColorBlendStateCreateInfo colorBlendStateCreateInfo = initVulkanStructure();
    colorBlendStateCreateInfo.attachmentCount                     = 1;
    colorBlendStateCreateInfo.pAttachments                        = &colorBlendAttachmentState;

    VkPipelineMultisampleStateCreateInfo multisampleState = initVulkanStructure();
    multisampleState.rasterizationSamples                 = msaaSamples;
    multisampleState.sampleShadingEnable                  = isMsaaTest;
    multisampleState.minSampleShading                     = 1.0;

    VkPipelineRenderingCreateInfo renderingCreateInfo = initVulkanStructure();
    renderingCreateInfo.colorAttachmentCount          = 1;
    renderingCreateInfo.pColorAttachmentFormats       = &imageFormat;

    // Pipeline
    GraphicsPipelineWrapper pipelineWrapper(vki, vk, physicalDevice, device, deviceExtensions, pipelineType);
    pipelineWrapper.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
        .setDefaultRasterizationState()
        .setDefaultDepthStencilState()
        .setMonolithicPipelineLayout(pipelineLayout)
        .setupVertexInputState(&vertexInputState)
        .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, VK_NULL_HANDLE, 0u, vertShader, 0, {},
                                          {}, {}, 0, nullptr, &renderingCreateInfo)
        .setupFragmentShaderState(pipelineLayout, VK_NULL_HANDLE, 0u, fragShader, nullptr, &multisampleState)
        .setupFragmentOutputState(VK_NULL_HANDLE, 0u, &colorBlendStateCreateInfo, &multisampleState)
        .buildPipeline();

    const auto recordRenderPass =
        [&](VkCommandBuffer cmd, VkPipelineLayout layout, GraphicsPipelineWrapper &pipeline, VkDescriptorSet descSet)
    {
        pipeline.bind(cmd);
        vk.cmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0u, 1u, &descSet, 0u, nullptr);
        vk.cmdDraw(cmd, 4u, 1u, 0u, 0u);
    };

    if (m_groupParams->useSecondaryCmdBuffer)
    {
        DE_ASSERT(!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass);

        const VkCommandBufferInheritanceRenderingInfo inheritanceRenderingInfo = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO,
            nullptr,
            0u,
            0u,
            renderingCreateInfo.colorAttachmentCount,
            renderingCreateInfo.pColorAttachmentFormats,
            renderingCreateInfo.depthAttachmentFormat,
            renderingCreateInfo.stencilAttachmentFormat,
            msaaSamples,
        };

        const VkCommandBufferInheritanceInfo inheritanceInfo = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO,
            &inheritanceRenderingInfo,
            VK_NULL_HANDLE,
            0u,
            VK_NULL_HANDLE,
            VK_FALSE,
            0u,
            0u,
        };

        const VkCommandBufferBeginInfo beginInfo = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            nullptr,
            VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT,
            &inheritanceInfo,
        };

        vk.beginCommandBuffer(*secondaryCommandBuffer, &beginInfo);
        recordRenderPass(*secondaryCommandBuffer, *pipelineLayout, pipelineWrapper, *descriptorSet);
        endCommandBuffer(vk, *secondaryCommandBuffer);
    }

    // record primary command buffer
    beginCommandBuffer(vk, cmdBuffer);
    const auto renderingFlags =
        m_groupParams->useSecondaryCmdBuffer ? VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT : 0;

    std::unique_ptr<ShaderWrapper> fragInitShader;
    GraphicsPipelineWrapper msaaInitPipeline(vki, vk, physicalDevice, device, deviceExtensions, pipelineType);

    if (isMsaaTest)
    {
        // If the image is MSAA, can't copy into it from a buffer, so a shader is used to initialize it.
        fragInitShader.reset(new ShaderWrapper(vk, device, bc.get("frag_init")));
        VkPipelineMultisampleStateCreateInfo initMultisampleState = multisampleState;
        initMultisampleState.sampleShadingEnable                  = false;

        msaaInitPipeline.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
            .setDefaultRasterizationState()
            .setDefaultDepthStencilState()
            .setMonolithicPipelineLayout(msaaInitPipelineLayout)
            .setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(viewports, scissors, msaaInitPipelineLayout, VK_NULL_HANDLE, 0u,
                                              vertShader, 0, {}, {}, {}, 0, nullptr, &renderingCreateInfo)
            .setupFragmentShaderState(msaaInitPipelineLayout, VK_NULL_HANDLE, 0u, *fragInitShader, nullptr,
                                      &initMultisampleState)
            .setupFragmentOutputState(VK_NULL_HANDLE, 0u, &colorBlendStateCreateInfo, &initMultisampleState)
            .buildPipeline();

        // Barrier before draw to put the single-sampled and MSAA images in the right layout
        VkImageMemoryBarrier barrier =
            makeImageMemoryBarrier(0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                   VK_IMAGE_LAYOUT_GENERAL, *imageWithMemory, srr);
        vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_NONE, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u, 0u,
                              nullptr, 0u, nullptr, 1, &barrier);
        barrier.image = **msaaImageWithMemory;
        vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_NONE, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u, 0u,
                              nullptr, 0u, nullptr, 1, &barrier);

        VkRenderingAttachmentInfoKHR colorAttachment = initVulkanStructure();
        colorAttachment.imageView                    = *msaaImageView;
        colorAttachment.imageLayout                  = VK_IMAGE_LAYOUT_GENERAL;
        colorAttachment.loadOp                       = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        colorAttachment.storeOp                      = VK_ATTACHMENT_STORE_OP_STORE;

        // When primary command buffers are used, it's easy to merge the two render passes, so do
        // that for extra testing.
        const bool useSinglePass = !m_groupParams->useSecondaryCmdBuffer;
        if (useSinglePass)
        {
            colorAttachment.resolveMode        = VK_RESOLVE_MODE_AVERAGE_BIT;
            colorAttachment.resolveImageView   = *imageView;
            colorAttachment.resolveImageLayout = VK_IMAGE_LAYOUT_GENERAL;
            colorAttachment.storeOp            = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        }

        VkRenderingInfoKHR renderingInfo   = initVulkanStructure();
        renderingInfo.renderArea           = scissors[0];
        renderingInfo.layerCount           = 1;
        renderingInfo.colorAttachmentCount = 1u;
        renderingInfo.pColorAttachments    = &colorAttachment;

        vk.cmdBeginRendering(cmdBuffer, &renderingInfo);
        recordRenderPass(cmdBuffer, *msaaInitPipelineLayout, msaaInitPipeline, *msaaInitDescriptorSet);

        if (useSinglePass)
        {
            // Mid render pass barrier
            VkMemoryBarrier memoryBarrier =
                makeMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT);
            vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1u,
                                  &memoryBarrier, 0u, nullptr, 0u, nullptr);
        }
        else
        {
            endRendering(vk, cmdBuffer);

            // Barrier after draw, synchronizing with input attachment read in the next draw
            barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
            barrier.oldLayout     = VK_IMAGE_LAYOUT_GENERAL;
            vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1, &barrier);

            // Start the render pass where attachment is used as input.  Equivalent to `else` block, but
            // with a resolve attachment.
            renderingInfo.flags                = renderingFlags;
            colorAttachment.resolveMode        = VK_RESOLVE_MODE_AVERAGE_BIT;
            colorAttachment.resolveImageView   = *imageView;
            colorAttachment.resolveImageLayout = VK_IMAGE_LAYOUT_GENERAL;
            colorAttachment.loadOp             = VK_ATTACHMENT_LOAD_OP_LOAD;
            colorAttachment.storeOp            = VK_ATTACHMENT_STORE_OP_DONT_CARE;

            vk.cmdBeginRendering(cmdBuffer, &renderingInfo);
        }
    }
    else
    {
        copyBufferToImage(vk, cmdBuffer, *bufferWithMemory, bufferSize, copyRegions, VK_IMAGE_ASPECT_COLOR_BIT, 1, 1,
                          *imageWithMemory, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT);

        beginRendering(vk, cmdBuffer, *imageView, scissors[0], {}, VK_IMAGE_LAYOUT_GENERAL, VK_ATTACHMENT_LOAD_OP_LOAD,
                       renderingFlags);
    }

    if (m_groupParams->useSecondaryCmdBuffer)
        vk.cmdExecuteCommands(cmdBuffer, 1u, &secondaryCommandBuffer.get());
    else
        recordRenderPass(cmdBuffer, *pipelineLayout, pipelineWrapper, *descriptorSet);
    endRendering(vk, cmdBuffer);

    copyImageToBuffer(vk, cmdBuffer, *imageWithMemory, *bufferWithMemory, tcu::IVec2(imageSize),
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL);

    endCommandBuffer(vk, cmdBuffer);
    submitCommandsAndWait(vk, device, queue, cmdBuffer);

    invalidateAlloc(vk, device, allocation);

    // verify result by repeating logic from the shader;
    // in shader we add/substract 51 but in verification precision is not that important so we check range (40; 60)
    uint32_t failureCount = 0;
    uint8_t *bufferPtr    = static_cast<uint8_t *>(allocation.getHostPtr());
    for (uint32_t fragmentIndex = 0; fragmentIndex < proceduralData.size(); ++fragmentIndex)
    {
        uint8_t input  = proceduralData.at(fragmentIndex);
        uint8_t output = *(bufferPtr + fragmentIndex);
        if (input > 127)
            failureCount += ((output < input - 60) || (output > input - 40));
        else
            failureCount += ((output < input + 40) || (output > input + 60));
    }

    if (failureCount == 0)
        return tcu::TestStatus::pass("Pass");

    tcu::PixelBufferAccess resultAccess(mapVkFormat(imageFormat), imageSize, imageSize, 1, bufferPtr);
    m_context.getTestContext().getLog() << tcu::TestLog::ImageSet("Result", "")
                                        << tcu::TestLog::Image("Output", "", resultAccess) << tcu::TestLog::EndImageSet;

    std::string failString =
        std::string("Fail (" + std::to_string(100.0f * float(failureCount) / imageSize / imageSize) +
                    "% of fragments had wrong value)");
    return tcu::TestStatus::fail(failString);
}

class FragShaderOnlyColorTestInstance : public vkt::TestInstance
{
public:
    FragShaderOnlyColorTestInstance(Context &context, const SharedGroupParams grpParams)
        : vkt::TestInstance(context)
        , m_groupParams(grpParams)
        , m_renderSize(16)
    {
    }
    ~FragShaderOnlyColorTestInstance() = default;

protected:
    tcu::TestStatus iterate(void) override;

private:
    const SharedGroupParams m_groupParams;
    const uint32_t m_renderSize;
};

tcu::TestStatus FragShaderOnlyColorTestInstance::iterate()
{
    const InstanceInterface &vki          = m_context.getInstanceInterface();
    const VkPhysicalDevice physicalDevice = m_context.getPhysicalDevice();
    const DeviceInterface &vk             = m_context.getDeviceInterface();
    const VkDevice device                 = m_context.getDevice();
    const auto &deviceExtensions          = m_context.getDeviceExtensions();
    Allocator &memAlloc                   = m_context.getDefaultAllocator();
    VkQueue queue                         = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex       = m_context.getUniversalQueueFamilyIndex();

    const VkFormat imageFormat          = VK_FORMAT_R32_UINT;
    const uint32_t colorAttachmentCount = 4u;
    const uint32_t inputAttachmentCount = colorAttachmentCount - 1u;
    const uint32_t exportedAttachment   = colorAttachmentCount - 1u;

    const VkImageSubresourceRange colorSRR = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const VkImageSubresourceLayers colorSL = makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const VkBufferImageCopy copyRegion     = makeBufferImageCopy({m_renderSize, m_renderSize, 1u}, colorSL);

    const std::vector<VkViewport> viewports{makeViewport(m_renderSize, m_renderSize)};
    const std::vector<VkRect2D> scissors{makeRect2D(m_renderSize, m_renderSize)};

    const uint32_t writtenValues[]  = {1u, 10u, 100u};
    const uint32_t writeLocations[] = {2u, 0u, 1u, VK_ATTACHMENT_UNUSED};
    const uint32_t inputIndices[]   = {1u, 2u, 0u, VK_ATTACHMENT_UNUSED};
    const uint32_t readLocations[]  = {VK_ATTACHMENT_UNUSED, VK_ATTACHMENT_UNUSED, VK_ATTACHMENT_UNUSED, 0u};

    uint32_t valuePerAttachment[colorAttachmentCount];
    for (uint32_t attIndex = 0; attIndex < colorAttachmentCount; ++attIndex)
        if (writeLocations[attIndex] != VK_ATTACHMENT_UNUSED)
            valuePerAttachment[attIndex] = writtenValues[writeLocations[attIndex]];
        else
            valuePerAttachment[attIndex] = 0u;

    uint32_t expectedValue = 0u;
    for (uint32_t attIndex = 0; attIndex < colorAttachmentCount; ++attIndex)
        if (inputIndices[attIndex] != VK_ATTACHMENT_UNUSED)
            expectedValue += (inputIndices[attIndex] + 1u) * valuePerAttachment[attIndex];

    VkRenderingAttachmentInfo colorAttachment = initVulkanStructure();
    colorAttachment.imageLayout               = VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR;
    colorAttachment.loadOp                    = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp                   = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.clearValue                = makeClearValueColorU32(0u, 0u, 0u, 0u);
    const VkImageMemoryBarrier colorImageBarrier =
        makeImageMemoryBarrier(0u, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR, VK_NULL_HANDLE, colorSRR);
    const VkImageUsageFlags imageUsage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    std::vector<ImageWithMemorySp> images(colorAttachmentCount, ImageWithMemorySp());
    std::vector<VkImageViewSp> imageViews(colorAttachmentCount, VkImageViewSp());
    std::vector<VkFormat> colorImageFormats(colorAttachmentCount, imageFormat);
    std::vector<VkRenderingAttachmentInfo> colorAttachments(colorAttachmentCount, colorAttachment);
    std::vector<VkImageMemoryBarrier> colorImageBarriers(colorAttachmentCount, colorImageBarrier);
    std::vector<VkDescriptorImageInfo> colorImageDescriptors(
        colorAttachmentCount,
        makeDescriptorImageInfo(VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR));

    for (uint32_t attIndex = 0; attIndex < colorAttachmentCount; ++attIndex)
    {
        images[attIndex]     = createImage(m_context, m_renderSize, imageFormat, imageUsage);
        imageViews[attIndex] = VkImageViewSp(new vk::Move<VkImageView>(
            makeImageView(vk, device, **images[attIndex], VK_IMAGE_VIEW_TYPE_2D, imageFormat, colorSRR)));

        colorImageBarriers[attIndex].image        = **images[attIndex];
        colorAttachments[attIndex].imageView      = **imageViews[attIndex];
        colorImageDescriptors[attIndex].imageView = **imageViews[attIndex];
    }

    const VkDeviceSize outputBufferSize = static_cast<VkDeviceSize>(m_renderSize * m_renderSize * sizeof(uint32_t));
    BufferWithMemory outputBuffer(vk, device, memAlloc,
                                  makeBufferCreateInfo(outputBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT),
                                  MemoryRequirement::HostVisible);

    Move<VkDescriptorPool> descriptorPool =
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, inputAttachmentCount)
            .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);

    DescriptorSetLayoutBuilder descriptorSetLayoutBuilder;
    for (uint32_t i = 0; i < inputAttachmentCount; ++i)
        descriptorSetLayoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT);
    Move<VkDescriptorSetLayout> descriptorSetLayout = descriptorSetLayoutBuilder.build(vk, device);
    Move<VkDescriptorSet> descriptorSet = makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayout);

    DescriptorSetUpdateBuilder descriptorSetUpdateBuilder;
    for (uint32_t attIndex = 0; attIndex < colorAttachmentCount; ++attIndex)
    {
        if (inputIndices[attIndex] == VK_ATTACHMENT_UNUSED)
            continue;

        descriptorSetUpdateBuilder.writeSingle(*descriptorSet,
                                               DescriptorSetUpdateBuilder::Location::binding(inputIndices[attIndex]),
                                               VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &colorImageDescriptors[attIndex]);
    }
    descriptorSetUpdateBuilder.update(vk, device);

    PipelineLayoutWrapper writePipelineLayout(m_groupParams->pipelineConstructionType, vk, device);
    PipelineLayoutWrapper readPipelineLayout(m_groupParams->pipelineConstructionType, vk, device, *descriptorSetLayout);

    ShaderWrapper vertShader(vk, device, m_context.getBinaryCollection().get("vert"));
    ShaderWrapper writeFragShader(vk, device, m_context.getBinaryCollection().get("frag0"));
    ShaderWrapper readFragShader(vk, device, m_context.getBinaryCollection().get("frag1"));

    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    VkPipelineColorBlendAttachmentState colorBlendAttachmentState = {};
    colorBlendAttachmentState.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    const std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachmentStates(colorAttachmentCount,
                                                                                      colorBlendAttachmentState);
    VkPipelineColorBlendStateCreateInfo colorBlendStateCreateInfo = initVulkanStructure();
    colorBlendStateCreateInfo.attachmentCount                     = de::sizeU32(colorBlendAttachmentStates);
    colorBlendStateCreateInfo.pAttachments                        = de::dataOrNull(colorBlendAttachmentStates);

    VkRenderingAttachmentLocationInfo writeLocationInfo = initVulkanStructure();
    writeLocationInfo.colorAttachmentCount              = colorAttachmentCount;
    writeLocationInfo.pColorAttachmentLocations         = writeLocations;

    VkRenderingAttachmentLocationInfo readLocationInfo = initVulkanStructure();
    readLocationInfo.colorAttachmentCount              = colorAttachmentCount;
    readLocationInfo.pColorAttachmentLocations         = readLocations;

    VkRenderingInputAttachmentIndexInfo readInputIndexInfo = initVulkanStructure();
    readInputIndexInfo.colorAttachmentCount                = colorAttachmentCount;
    readInputIndexInfo.pColorAttachmentInputIndices        = inputIndices;

    VkPipelineRenderingCreateInfo renderingCreateInfo = initVulkanStructure();
    renderingCreateInfo.colorAttachmentCount          = colorAttachmentCount;
    renderingCreateInfo.pColorAttachmentFormats       = colorImageFormats.data();

    GraphicsPipelineWrapper writeGraphicsPipeline(vki, vk, physicalDevice, device, deviceExtensions,
                                                  m_groupParams->pipelineConstructionType);
    writeGraphicsPipeline.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
        .setDefaultRasterizationState()
        .setDefaultDepthStencilState()
        .setDefaultMultisampleState()
        .setMonolithicPipelineLayout(writePipelineLayout)
        .setupVertexInputState(&vertexInputState)
        .setupPreRasterizationShaderState(viewports, scissors, writePipelineLayout, VK_NULL_HANDLE, 0u, vertShader, 0,
                                          {}, {}, {}, 0, nullptr, &renderingCreateInfo)
        .setupFragmentShaderState(writePipelineLayout, VK_NULL_HANDLE, 0u, writeFragShader)
        .setupFragmentOutputState(VK_NULL_HANDLE, 0u, &colorBlendStateCreateInfo, nullptr, VK_NULL_HANDLE, nullptr,
                                  &writeLocationInfo)
        .buildPipeline();

    GraphicsPipelineWrapper readGraphicsPipeline(vki, vk, physicalDevice, device, deviceExtensions,
                                                 m_groupParams->pipelineConstructionType);
    readGraphicsPipeline.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
        .setDefaultRasterizationState()
        .setDefaultDepthStencilState()
        .setDefaultMultisampleState()
        .setMonolithicPipelineLayout(readPipelineLayout)
        .setupVertexInputState(&vertexInputState)
        .setupPreRasterizationShaderState(viewports, scissors, readPipelineLayout, VK_NULL_HANDLE, 0u, vertShader, 0,
                                          {}, {}, {}, 0, nullptr, &renderingCreateInfo)
        .setupFragmentShaderState(readPipelineLayout, VK_NULL_HANDLE, 0u, readFragShader, nullptr, nullptr, nullptr,
                                  VK_NULL_HANDLE, {}, &readInputIndexInfo)
        .setupFragmentOutputState(VK_NULL_HANDLE, 0u, &colorBlendStateCreateInfo, nullptr, VK_NULL_HANDLE, nullptr,
                                  &readLocationInfo)
        .buildPipeline();

    VkRenderingInfo renderingInfo = initVulkanStructure();
    renderingInfo.flags =
        (m_groupParams->useSecondaryCmdBuffer ? VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT : 0);
    renderingInfo.renderArea           = scissors[0];
    renderingInfo.layerCount           = 1u;
    renderingInfo.colorAttachmentCount = de::sizeU32(colorAttachments);
    renderingInfo.pColorAttachments    = de::dataOrNull(colorAttachments);

    auto commandPool = createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex);
    auto commandBuffer        = allocateCommandBuffer(vk, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    VkCommandBuffer cmdBuffer = *commandBuffer;

    Move<VkCommandBuffer> writeSecondary;
    Move<VkCommandBuffer> readSecondary;

    if (m_groupParams->useSecondaryCmdBuffer)
    {
        // Building the pipelines chained readInputIndexInfo to readLocationInfo, so chain copies with no pNext
        VkRenderingInputAttachmentIndexInfo readInheritanceInputIndexInfo = readInputIndexInfo;
        readInheritanceInputIndexInfo.pNext                               = nullptr;

        VkRenderingAttachmentLocationInfo readInheritanceLocationInfo = readLocationInfo;
        readInheritanceLocationInfo.pNext                             = &readInheritanceInputIndexInfo;

        VkCommandBufferInheritanceRenderingInfo inheritanceRenderingInfo = initVulkanStructure(&writeLocationInfo);
        inheritanceRenderingInfo.colorAttachmentCount                    = renderingCreateInfo.colorAttachmentCount;
        inheritanceRenderingInfo.pColorAttachmentFormats                 = renderingCreateInfo.pColorAttachmentFormats;
        inheritanceRenderingInfo.rasterizationSamples                    = VK_SAMPLE_COUNT_1_BIT;

        const VkCommandBufferInheritanceInfo inheritanceInfo = initVulkanStructure(&inheritanceRenderingInfo);

        VkCommandBufferBeginInfo beginInfo = initVulkanStructure();
        beginInfo.flags                    = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
        beginInfo.pInheritanceInfo         = &inheritanceInfo;

        writeSecondary = allocateCommandBuffer(vk, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);
        vk.beginCommandBuffer(*writeSecondary, &beginInfo);
        writeGraphicsPipeline.bind(*writeSecondary);
        vk.cmdDraw(*writeSecondary, 4u, 1u, 0u, 0u);
        endCommandBuffer(vk, *writeSecondary);

        inheritanceRenderingInfo.pNext = &readInheritanceLocationInfo;

        readSecondary = allocateCommandBuffer(vk, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);
        vk.beginCommandBuffer(*readSecondary, &beginInfo);
        readGraphicsPipeline.bind(*readSecondary);
        vk.cmdBindDescriptorSets(*readSecondary, VK_PIPELINE_BIND_POINT_GRAPHICS, *readPipelineLayout, 0u, 1u,
                                 &*descriptorSet, 0u, nullptr);
        vk.cmdDraw(*readSecondary, 4u, 1u, 0u, 0u);
        endCommandBuffer(vk, *readSecondary);
    }

    beginCommandBuffer(vk, cmdBuffer);

    vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          0u, 0u, nullptr, 0u, nullptr, de::sizeU32(colorImageBarriers),
                          de::dataOrNull(colorImageBarriers));

    vk.cmdBeginRendering(cmdBuffer, &renderingInfo);

    vk.cmdSetRenderingAttachmentLocations(cmdBuffer, &writeLocationInfo);

    if (m_groupParams->useSecondaryCmdBuffer)
    {
        vk.cmdExecuteCommands(cmdBuffer, 1u, &*writeSecondary);
    }
    else
    {
        writeGraphicsPipeline.bind(cmdBuffer);
        vk.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
    }

    const VkMemoryBarrier memoryBarrier =
        makeMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT);
    vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1u, &memoryBarrier, 0u,
                          nullptr, 0u, nullptr);

    vk.cmdSetRenderingAttachmentLocations(cmdBuffer, &readLocationInfo);
    vk.cmdSetRenderingInputAttachmentIndices(cmdBuffer, &readInputIndexInfo);

    if (m_groupParams->useSecondaryCmdBuffer)
    {
        vk.cmdExecuteCommands(cmdBuffer, 1u, &*readSecondary);
    }
    else
    {
        readGraphicsPipeline.bind(cmdBuffer);
        vk.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *readPipelineLayout, 0u, 1u,
                                 &*descriptorSet, 0u, nullptr);
        vk.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
    }

    vk.cmdEndRendering(cmdBuffer);

    const VkImageMemoryBarrier copyBarrier = makeImageMemoryBarrier(
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR,
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, **images[exportedAttachment], colorSRR);
    vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u,
                          0u, nullptr, 0u, nullptr, 1u, &copyBarrier);
    vk.cmdCopyImageToBuffer(cmdBuffer, **images[exportedAttachment], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            *outputBuffer, 1u, &copyRegion);

    endCommandBuffer(vk, cmdBuffer);
    submitCommandsAndWait(vk, device, queue, cmdBuffer);

    const Allocation &bufferAllocation = outputBuffer.getAllocation();
    invalidateAlloc(vk, device, bufferAllocation);

    const uint32_t *bufferPtr = static_cast<uint32_t *>(bufferAllocation.getHostPtr());
    for (uint32_t i = 0; i < m_renderSize * m_renderSize; ++i)
    {
        if (bufferPtr[i] != expectedValue)
        {
            m_context.getTestContext().getLog()
                << tcu::TestLog::Message << "Result for exported attachment: expected " << expectedValue << " got "
                << bufferPtr[i] << " at index " << i << tcu::TestLog::EndMessage;
            return tcu::TestStatus::fail("Fail");
        }
    }

    return tcu::TestStatus::pass("Pass");
}

class LocalReadTestCase : public vkt::TestCase
{
public:
    LocalReadTestCase(tcu::TestContext &context, const std::string &name, TestType testType, SharedGroupParams sgp);
    virtual ~LocalReadTestCase(void) = default;

protected:
    void checkSupport(Context &context) const override;
    void initPrograms(SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override;

    SharedGroupParams m_groupParams;
    TestType m_testType;
};

LocalReadTestCase::LocalReadTestCase(tcu::TestContext &context, const std::string &name, TestType testType,
                                     SharedGroupParams sgp)
    : vkt::TestCase(context, name)
    , m_groupParams(sgp)
    , m_testType(testType)
{
}

void LocalReadTestCase::checkSupport(Context &context) const
{
    const InstanceInterface &vki    = context.getInstanceInterface();
    VkPhysicalDevice physicalDevice = context.getPhysicalDevice();

    context.requireDeviceFunctionality("VK_KHR_dynamic_rendering_local_read");
    checkPipelineConstructionRequirements(vki, physicalDevice, m_groupParams->pipelineConstructionType);

    if (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_LARGE_INDEX)
    {
        const auto &limits = getPhysicalDeviceProperties(vki, physicalDevice).limits;
        if (limits.maxPerStageDescriptorInputAttachments < 21)
            TCU_THROW(NotSupportedError, "maxPerStageDescriptorInputAttachments is too small");
    }
    else if ((m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_DEPTH_CLEAR) ||
             (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_STENCIL_CLEAR))
    {
        VkImageFormatProperties imageFormatProperties;
        VkFormat format = VK_FORMAT_D32_SFLOAT;
        if (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_STENCIL_CLEAR)
            format = VK_FORMAT_S8_UINT;
        if (vki.getPhysicalDeviceImageFormatProperties(
                physicalDevice, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT, 0,
                &imageFormatProperties))
            TCU_THROW(NotSupportedError, "Depth/stencil format not supported");
    }
    else if (m_testType == TestType::INTERACTION_WITH_COLOR_WRITE_ENABLE)
        context.requireDeviceFunctionality("VK_EXT_color_write_enable");
    else if (m_testType == TestType::INTERACTION_WITH_GRAPHICS_PIPELINE_LIBRARY ||
             m_testType == TestType::REMAP_SINGLE_ATTACHMENT_FAST_LIB)
        context.requireDeviceFunctionality("VK_EXT_graphics_pipeline_library");
    else if (m_testType == TestType::INTERACTION_WITH_SHADER_OBJECT ||
             m_testType == TestType::REMAP_SINGLE_ATTACHMENT_SHADER_OBJECT || m_testType == TestType::FEEDBACK_LOOP_ESO)
        context.requireDeviceFunctionality("VK_EXT_shader_object");
    else if (m_testType == TestType::REMAP_SINGLE_ATTACHMENT_MONOLITHIC ||
             m_testType == TestType::REMAP_SINGLE_ATTACHMENT_FAST_LIB)
        context.requireDeviceFunctionality("VK_EXT_extended_dynamic_state");
    else if (m_testType == TestType::INTERACTION_WITH_EXTENDED_DYNAMIC_STATE3)
    {
        context.requireDeviceFunctionality("VK_EXT_extended_dynamic_state3");
        if (!context.getExtendedDynamicState3FeaturesEXT().extendedDynamicState3RasterizationSamples)
            TCU_THROW(NotSupportedError, "extendedDynamicState3RasterizationSamples not supported");
    }

    if ((context.getEquivalentApiVersion() > VK_API_VERSION_1_3) &&
        !context.getDeviceVulkan14Properties().dynamicRenderingLocalReadDepthStencilAttachments)
    {
        if ((m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_SAME_INDEX) ||
            (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX) ||
            (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_LARGE_INDEX) ||
            (m_testType == TestType::DEPTH_MAPPING_STENCIL_NOT) ||
            (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_DEPTH_CLEAR) ||
            (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_STENCIL_CLEAR))
            TCU_THROW(NotSupportedError, "dynamicRenderingLocalReadDepthStencilAttachments not supported");
    }
}

void LocalReadTestCase::initPrograms(SourceCollections &programCollection) const
{
    // vertex shader generates fullscreen quad
    std::string vertSrc("#version 450\n"
                        "void main (void)\n"
                        "{\n"
                        "  const float x = (-1.0+2.0*((gl_VertexIndex & 2)>>1));\n"
                        "  const float y = ( 1.0-2.0* (gl_VertexIndex % 2));\n"
                        "  gl_Position = vec4(x, y, 0.6, 1.0);\n"
                        "}\n");
    auto &glslSources = programCollection.glslSources;
    glslSources.add("vert") << glu::VertexSource(vertSrc);

    // helper lambda that generates fragment shader that writes to specified number of color attachments
    auto generateWriteFragSource = [](uint32_t colorAttachmentCount)
    {
        std::stringstream fragSrc;
        fragSrc << "#version 450\n"
                   "layout(push_constant) uniform InputDraw {\n"
                   "  uint count;\n"
                   "} inputDraw;\n";
        for (uint32_t i = 0; i < colorAttachmentCount; ++i)
            fragSrc << "layout(location=" << i << ") out uint outColor" << i << ";\n";
        fragSrc << "void main()\n{\n";
        for (uint32_t i = 0; i < colorAttachmentCount; ++i)
        {
            fragSrc << "  outColor" << i << " = 2u * inputDraw.count + " << i + 1 << ";\n";
            fragSrc << "  outColor" << i << " *= "
                    << "outColor" << i << ";\n";
        }
        fragSrc << "}\n";
        return fragSrc.str();
    };

    // helper lambda that generates fragment shader that reads from specified number of input attachments
    auto generateReadFragSource = [](uint32_t inputAttachmentCount, bool useDepth = true, bool useStencil = true)
    {
        uint32_t colorInputAttachmentCount = inputAttachmentCount - useDepth - useStencil;
        std::stringstream fragSrc;
        fragSrc << "#version 450\n";
        for (uint32_t i = 0; i < colorInputAttachmentCount; ++i)
            fragSrc << "layout(input_attachment_index=" << i << ", binding=" << i << ") uniform usubpassInput inColor"
                    << i << ";\n";

        if (useDepth)
            fragSrc << "layout(input_attachment_index = " << colorInputAttachmentCount
                    << ", binding = " << colorInputAttachmentCount << ") uniform subpassInput inDepth;\n";
        if (useStencil)
            fragSrc << "layout(input_attachment_index = " << colorInputAttachmentCount + 1
                    << ", binding = " << colorInputAttachmentCount + 1 << ") uniform usubpassInput inStencil;\n";

        fragSrc << "layout(set=1, binding=0, std430) writeonly buffer Output\n{\n"
                   "  uint v[];\n"
                   "} outBuffer;\n"
                   "void main()\n{\n"
                   "  uint result = 0;\n";
        for (uint32_t i = 0; i < colorInputAttachmentCount; ++i)
            fragSrc << "  result = result + " << (i + 1) << " * subpassLoad(inColor" << i << ").x; \n";

        if (useDepth)
            fragSrc << "  result = result + uint(subpassLoad(inDepth).x * 1000);\n"; // 0.6*1000
        if (useStencil)
            fragSrc << "  result = result + uint(subpassLoad(inStencil).x * 1000);\n"; // 1 * 1000

        fragSrc << "  const uvec2 i = uvec2(trunc(gl_FragCoord.xy));\n"
                   "  outBuffer.v[i.x+i.y*16] = result;\n"
                   "}\n";
        return fragSrc.str();
    };

    if (m_testType == TestType::MAX_INPUT_ATTACHMENTS)
    {
        // generate fragment shader for maximal number of input attachments;
        // during test execution proper shader will be picked
        for (uint32_t inputAttachmentCount : inputAttachmentsPossibleValues)
        {
            // subtract 2 because we will write to depth and stencil and those
            // attachments will later consume 2 input attachment slots
            uint32_t colorAttachmentCount = inputAttachmentCount - 2u;
            glslSources.add(std::string("frag0_") + std::to_string(colorAttachmentCount))
                << glu::FragmentSource(generateWriteFragSource(colorAttachmentCount));
        }
    }
    else if (m_testType == TestType::MAX_ATTACHMENTS_REMAPPED_REPEATEDLY)
    {
        glslSources.add("frag0") << glu::FragmentSource(generateWriteFragSource(2));
    }
    else if (m_testType == TestType::UNUSED_WRITEN_DISCARDED)
    {
        glslSources.add("frag0") << glu::FragmentSource(generateWriteFragSource(4));
        glslSources.add("frag1") << glu::FragmentSource(generateReadFragSource(6));
        glslSources.add("frag1_no_ds") << glu::FragmentSource(generateReadFragSource(4, false, false));
    }
    else if (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX)
    {
        glslSources.add("frag0") << glu::FragmentSource(generateWriteFragSource(2));

        // Per spec, if either of pDepthInputAttachmentIndex or pStencilInputAttachmentIndex are set to
        // NULL it means that these are only accessible in the shader if the shader does not associate
        // these input attachments with an InputAttachmentIndex.

        // NOTE at the memoment glslang doesn't support input attachments without
        // input_attachment_index qualifiers

        //std::string fragSrc(
        //    "#version 450\n"
        //    "layout(input_attachment_index=0, binding=0) uniform usubpassInput inColor0;\n"
        //    "layout(input_attachment_index=1, binding=1) uniform usubpassInput inColor1;\n"
        //    "layout(binding=2) uniform  subpassInput inDepth;\n"
        //    "layout(binding=3) uniform usubpassInput inStencil;\n"
        //    "layout(set=1, binding=0, std430) writeonly buffer Output\n{\n"
        //    "  uint v[];\n"
        //    "} outBuffer;\n"
        //    "void main()\n{\n"
        //    "  uint result = subpassLoad(inColor0).x + subpassLoad(inColor1).x;\n"   // 1 + 2
        //    "  result = result + uint(subpassLoad(inDepth).x * 1000);\n"             // 0.6*1000
        //    "  result = result + uint(subpassLoad(inStencil).x * 100);\n"            // 1*100
        //    "  const uvec2 i = uvec2(trunc(gl_FragCoord.xy));\n"
        //    "  outBuffer.v[i.x+i.y*16] = result;\n"
        // "}\n");
        //glslSources.add("frag1") << glu::FragmentSource(fragSrc);

        programCollection.spirvAsmSources.add("frag1") << "OpCapability Shader\n"
                                                          "OpCapability InputAttachment\n"
                                                          "%1 = OpExtInstImport \"GLSL.std.450\";\n"
                                                          "OpMemoryModel Logical GLSL450\n"
                                                          "OpEntryPoint Fragment %4 \"main\" %51\n"
                                                          "OpExecutionMode %4 OriginUpperLeft\n"
                                                          "OpDecorate %11 DescriptorSet 0\n"
                                                          "OpDecorate %11 Binding 0\n"
                                                          "OpDecorate %11 InputAttachmentIndex 0\n"
                                                          "OpDecorate %21 DescriptorSet 0\n"
                                                          "OpDecorate %21 Binding 1\n"
                                                          "OpDecorate %21 InputAttachmentIndex 1\n"
                                                          "OpDecorate %30 DescriptorSet 0\n"
                                                          "OpDecorate %30 Binding 2\n"
                                                          //"OpDecorate %30 InputAttachmentIndex 2\n"
                                                          "OpDecorate %40 DescriptorSet 0\n"
                                                          "OpDecorate %40 Binding 3\n"
                                                          //"OpDecorate %40 InputAttachmentIndex 3\n"
                                                          "OpDecorate %51 BuiltIn FragCoord\n"
                                                          "OpDecorate %57 ArrayStride 4\n"
                                                          "OpMemberDecorate %58 0 NonReadable\n"
                                                          "OpMemberDecorate %58 0 Offset 0\n"
                                                          "OpDecorate %58 BufferBlock\n"
                                                          "OpDecorate %60 DescriptorSet 1\n"
                                                          "OpDecorate %60 Binding 0\n"
                                                          "%2 = OpTypeVoid\n"
                                                          "%3 = OpTypeFunction %2\n"
                                                          "%6 = OpTypeInt 32 0\n"
                                                          "%7 = OpTypePointer Function %6\n"
                                                          "%9 = OpTypeImage %6 SubpassData 0 0 0 2 Unknown\n"
                                                          "%10 = OpTypePointer UniformConstant %9\n"
                                                          "%11 = OpVariable %10 UniformConstant\n"
                                                          "%13 = OpTypeInt 32 1\n"
                                                          "%14 = OpConstant %13 0\n"
                                                          "%15 = OpTypeVector %13 2\n"
                                                          "%16 = OpConstantComposite %15 %14 %14\n"
                                                          "%17 = OpTypeVector %6 4\n"
                                                          "%19 = OpConstant %6 0\n"
                                                          "%21 = OpVariable %10 UniformConstant\n"
                                                          "%27 = OpTypeFloat 32\n"
                                                          "%28 = OpTypeImage %27 SubpassData 0 0 0 2 Unknown\n"
                                                          "%29 = OpTypePointer UniformConstant %28\n"
                                                          "%30 = OpVariable %29 UniformConstant\n"
                                                          "%32 = OpTypeVector %27 4\n"
                                                          "%35 = OpConstant %27 1000\n"
                                                          "%40 = OpVariable %10 UniformConstant\n"
                                                          "%44 = OpConstant %6 100\n"
                                                          "%47 = OpTypeVector %6 2\n"
                                                          "%48 = OpTypePointer Function %47\n"
                                                          "%50 = OpTypePointer Input %32\n"
                                                          "%51 = OpVariable %50 Input\n"
                                                          "%52 = OpTypeVector %27 2\n"
                                                          "%57 = OpTypeRuntimeArray %6\n"
                                                          "%58 = OpTypeStruct %57\n"
                                                          "%59 = OpTypePointer Uniform %58\n"
                                                          "%60 = OpVariable %59 Uniform\n"
                                                          "%63 = OpConstant %6 1\n"
                                                          "%66 = OpConstant %6 16\n"
                                                          "%70 = OpTypePointer Uniform %6\n"
                                                          "%4 = OpFunction %2 None %3\n"
                                                          "%5 = OpLabel\n"
                                                          "%8 = OpVariable %7 Function\n"
                                                          "%49 = OpVariable %48 Function\n"
                                                          "%12 = OpLoad %9 %11\n"
                                                          "%18 = OpImageRead %17 %12 %16\n"
                                                          "%20 = OpCompositeExtract %6 %18 0\n"
                                                          "%22 = OpLoad %9 %21\n"
                                                          "%23 = OpImageRead %17 %22 %16\n"
                                                          "%24 = OpCompositeExtract %6 %23 0\n"
                                                          "%25 = OpIAdd %6 %20 %24\n"
                                                          "OpStore %8 %25\n"
                                                          "%26 = OpLoad %6 %8\n"
                                                          "%31 = OpLoad %28 %30\n"
                                                          "%33 = OpImageRead %32 %31 %16\n"
                                                          "%34 = OpCompositeExtract %27 %33 0\n"
                                                          "%36 = OpFMul %27 %34 %35\n"
                                                          "%37 = OpConvertFToU %6 %36\n"
                                                          "%38 = OpIAdd %6 %26 %37\n"
                                                          "OpStore %8 %38\n"
                                                          "%39 = OpLoad %6 %8\n"
                                                          "%41 = OpLoad %9 %40\n"
                                                          "%42 = OpImageRead %17 %41 %16\n"
                                                          "%43 = OpCompositeExtract %6 %42 0\n"
                                                          "%45 = OpIMul %6 %43 %44\n"
                                                          "%46 = OpIAdd %6 %39 %45\n"
                                                          "OpStore %8 %46\n"
                                                          "%53 = OpLoad %32 %51\n"
                                                          "%54 = OpVectorShuffle %52 %53 %53 0 1\n"
                                                          "%55 = OpExtInst %52 %1 Trunc %54\n"
                                                          "%56 = OpConvertFToU %47 %55\n"
                                                          "OpStore %49 %56\n"
                                                          "%61 = OpAccessChain %7 %49 %19\n"
                                                          "%62 = OpLoad %6 %61\n"
                                                          "%64 = OpAccessChain %7 %49 %63\n"
                                                          "%65 = OpLoad %6 %64\n"
                                                          "%67 = OpIMul %6 %65 %66\n"
                                                          "%68 = OpIAdd %6 %62 %67\n"
                                                          "%69 = OpLoad %6 %8\n"
                                                          "%71 = OpAccessChain %70 %60 %14 %68\n"
                                                          "OpStore %71 %69\n"
                                                          "OpReturn\n"
                                                          "OpFunctionEnd\n";
    }
    else if ((m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_DEPTH_CLEAR) ||
             (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_STENCIL_CLEAR))
    {
        glslSources.add("frag0") << glu::FragmentSource(generateWriteFragSource(0));

        // NOTE at the memoment glslang doesn't support input attachments without
        // input_attachment_index qualifiers

        //std::map<std::string, std::string> specMap{{"SUBPASS_INPUT", "subpassInput inDepth"},
        //                                           {"SUBPASS_LOAD", "subpassLoad(inDepth).x * 1000"}};
        //if (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_STENCIL_CLEAR)
        //{
        //    specMap["SUBPASS_INPUT"] = "usubpassInput inStencil";
        //    specMap["SUBPASS_LOAD"]  = "subpassLoad(inStencil).x";
        //}
        //
        //std::string fragSrc("#version 450\n"
        //                    "layout(input_attachment_index=0, binding=0) uniform ${SUBPASS_INPUT};\n"
        //                    "layout(set=1, binding=0, std430) writeonly buffer Output\n{\n"
        //                    "  uint v[];\n"
        //                    "} outBuffer;\n"
        //                    "void main()\n{\n"
        //                    "  uint result = uint(${SUBPASS_LOAD});\n"
        //                    "  const uvec2 i = uvec2(trunc(gl_FragCoord.xy));\n"
        //                    "  outBuffer.v[i.x+i.y*16] = result;\n"
        //                    "}\n");
        //glslSources.add("frag1") << glu::FragmentSource(tcu::StringTemplate(fragSrc).specialize(specMap));

        std::string subpassType = "%10 = OpTypeImage %9 SubpassData 0 0 0 2 Unknown\n";
        std::string saveResult  = "%19 = OpImageRead %18 %13 %17\n"
                                  "%21 = OpCompositeExtract %9 %19 0\n"
                                  "%23 = OpFMul %9 %21 %22\n"
                                  "%24 = OpConvertFToU %6 %23\n"
                                  "OpStore %8 %24\n";
        if (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_STENCIL_CLEAR)
        {
            subpassType = "%10 = OpTypeImage %6 SubpassData 0 0 0 2 Unknown\n";
            saveResult  = "%19 = OpImageRead %50 %13 %17\n"
                          "%21 = OpCompositeExtract %6 %19 0\n"
                          "OpStore %8 %21\n";
        }

        programCollection.spirvAsmSources.add("frag1") << "OpCapability Shader\n"
                                                          "OpCapability InputAttachment\n"
                                                          "%1 = OpExtInstImport \"GLSL.std.450\"\n"
                                                          "OpMemoryModel Logical GLSL450\n"
                                                          "OpEntryPoint Fragment %4 \"main\" %29\n"
                                                          "OpExecutionMode %4 OriginUpperLeft\n"
                                                          "OpDecorate %12 Binding 0\n"
                                                          "OpDecorate %12 DescriptorSet 0\n"
                                                          //"OpDecorate %12 InputAttachmentIndex 0\n"
                                                          "OpDecorate %29 BuiltIn FragCoord\n"
                                                          "OpDecorate %35 ArrayStride 4\n"
                                                          "OpDecorate %36 BufferBlock\n"
                                                          "OpMemberDecorate %36 0 NonReadable\n"
                                                          "OpMemberDecorate %36 0 Offset 0\n"
                                                          "OpDecorate %38 NonReadable\n"
                                                          "OpDecorate %38 Binding 0\n"
                                                          "OpDecorate %38 DescriptorSet 1\n"
                                                          "%2 = OpTypeVoid\n"
                                                          "%3 = OpTypeFunction %2\n"
                                                          "%6 = OpTypeInt 32 0\n"
                                                          "%7 = OpTypePointer Function %6\n"
                                                          "%9 = OpTypeFloat 32\n"
                                                       << subpassType
                                                       << "%11 = OpTypePointer UniformConstant %10\n"
                                                          "%12 = OpVariable %11 UniformConstant\n"
                                                          "%14 = OpTypeInt 32 1\n"
                                                          "%15 = OpConstant %14 0\n"
                                                          "%16 = OpTypeVector %14 2\n"
                                                          "%17 = OpConstantComposite %16 %15 %15\n"
                                                          "%18 = OpTypeVector %9 4\n"
                                                          "%50 = OpTypeVector %6 4\n"
                                                          "%20 = OpConstant %6 0\n"
                                                          "%22 = OpConstant %9 1000\n"
                                                          "%25 = OpTypeVector %6 2\n"
                                                          "%26 = OpTypePointer Function %25\n"
                                                          "%28 = OpTypePointer Input %18\n"
                                                          "%29 = OpVariable %28 Input\n"
                                                          "%30 = OpTypeVector %9 2\n"
                                                          "%35 = OpTypeRuntimeArray %6\n"
                                                          "%36 = OpTypeStruct %35\n"
                                                          "%37 = OpTypePointer Uniform %36\n"
                                                          "%38 = OpVariable %37 Uniform\n"
                                                          "%41 = OpConstant %6 1\n"
                                                          "%44 = OpConstant %6 16\n"
                                                          "%48 = OpTypePointer Uniform %6\n"
                                                          "%4 = OpFunction %2 None %3\n"
                                                          "%5 = OpLabel\n"
                                                          "%8 = OpVariable %7 Function\n"
                                                          "%27 = OpVariable %26 Function\n"
                                                          "%13 = OpLoad %10 %12\n"
                                                       << saveResult
                                                       << "%31 = OpLoad %18 %29\n"
                                                          "%32 = OpVectorShuffle %30 %31 %31 0 1\n"
                                                          "%33 = OpExtInst %30 %1 Trunc %32\n"
                                                          "%34 = OpConvertFToU %25 %33\n"
                                                          "OpStore %27 %34\n"
                                                          "%39 = OpAccessChain %7 %27 %20\n"
                                                          "%40 = OpLoad %6 %39\n"
                                                          "%42 = OpAccessChain %7 %27 %41\n"
                                                          "%43 = OpLoad %6 %42\n"
                                                          "%45 = OpIMul %6 %43 %44\n"
                                                          "%46 = OpIAdd %6 %40 %45\n"
                                                          "%47 = OpLoad %6 %8\n"
                                                          "%49 = OpAccessChain %48 %38 %15 %46\n"
                                                          "OpStore %49 %47\n"
                                                          "OpReturn\n"
                                                          "OpFunctionEnd\n";
    }
    else if (m_testType == TestType::DEPTH_MAPPING_STENCIL_NOT)
    {
        glslSources.add("frag0") << glu::FragmentSource(generateWriteFragSource(4));
        glslSources.add("frag1") << glu::FragmentSource(generateReadFragSource(5, true, false));
    }
    else if ((m_testType == TestType::INTERACTION_WITH_COLOR_WRITE_ENABLE) ||
             (m_testType == TestType::INTERACTION_WITH_EXTENDED_DYNAMIC_STATE3))
    {
        glslSources.add("frag0") << glu::FragmentSource(generateWriteFragSource(4));
        glslSources.add("frag1") << glu::FragmentSource(generateReadFragSource(5, true, false));
        glslSources.add("frag1_no_ds") << glu::FragmentSource(generateReadFragSource(4, false, false));
    }
    else if (m_testType == TestType::INPUT_ATTACHMENTS_WITHOUT_MAPPING)
    {
        glslSources.add("frag0") << glu::FragmentSource(generateWriteFragSource(3));

        // NOTE at the memoment glslang doesn't support input attachments without
        // input_attachment_index qualifiers

        //std::string fragSrc(
        //    "#version 450\n"
        //    "layout(input_attachment_index = 0, binding = 0) uniform usubpassInput inColor0;\n"
        //    "layout(input_attachment_index = 1, binding = 1) uniform usubpassInput inColor1;\n"
        //    "layout(input_attachment_index = 2, binding = 2) uniform usubpassInput inColor2;\n"
        //    "layout(input_attachment_index = 3, binding = 3) uniform subpassInput inDepth;\n"
        //    "layout(set=1, binding=0, std430) writeonly buffer Output\n{\n"
        //    "  uint v[];\n"
        //    "} outBuffer;\n"
        //    "void main()\n{\n"
        //    "  const uvec2 i = uvec2(trunc(gl_FragCoord.xy));\n"
        //    "  uint result = subpassLoad(inColor0).x + 2*subpassLoad(inColor1).x + 3*subpassLoad(inColor2).x;\n"
        //    "  outBuffer.v[i.x+i.y*16] = result + uint(subpassLoad(inDepth).x * 1000);\n"
        //    "}\n");
        //glslSources.add("frag1") << glu::FragmentSource(fragSrc);

        tcu::StringTemplate fragTemplate(R"(OpCapability Shader
                                            OpCapability InputAttachment
                                           %1 = OpExtInstImport "GLSL.std.450"
                                           OpMemoryModel Logical GLSL450
                                           OpEntryPoint Fragment %4 "main" %13
                                           OpExecutionMode %4 OriginUpperLeft
                                           OpDecorate %13 BuiltIn FragCoord
                                           OpDecorate %23 DescriptorSet 0
                                           OpDecorate %23 Binding 0
                                           OpDecorate %23 InputAttachmentIndex 0
                                           OpDecorate %34 DescriptorSet 0
                                           OpDecorate %34 Binding 1
                                           OpDecorate %34 InputAttachmentIndex 1
                                           OpDecorate %41 DescriptorSet 0
                                           OpDecorate %41 Binding 2
                                           OpDecorate %41 InputAttachmentIndex 2
                                           OpDecorate %47 ArrayStride 4
                                           OpMemberDecorate %48 0 NonReadable
                                           OpMemberDecorate %48 0 Offset 0
                                           OpDecorate %48 BufferBlock
                                           OpDecorate %50 DescriptorSet 1
                                           OpDecorate %50 Binding 0
                                           ${DECORATIONS:default=}
                                           %2 = OpTypeVoid
                                           %3 = OpTypeFunction %2
                                           %6 = OpTypeInt 32 0
                                           %7 = OpTypeVector %6 2
                                           %8 = OpTypePointer Function %7
                                           %10 = OpTypeFloat 32
                                           %11 = OpTypeVector %10 4
                                           %12 = OpTypePointer Input %11
                                           %13 = OpVariable %12 Input
                                           %14 = OpTypeVector %10 2
                                           %19 = OpTypePointer Function %6
                                           %21 = OpTypeImage %6 SubpassData 0 0 0 2 Unknown
                                           %22 = OpTypePointer UniformConstant %21
                                           %23 = OpVariable %22 UniformConstant
                                           %25 = OpTypeInt 32 1
                                           %26 = OpConstant %25 0
                                           %27 = OpTypeVector %25 2
                                           %28 = OpConstantComposite %27 %26 %26
                                           %29 = OpTypeVector %6 4
                                           %31 = OpConstant %6 0
                                           %33 = OpConstant %6 2
                                           %34 = OpVariable %22 UniformConstant
                                           %40 = OpConstant %6 3
                                           %41 = OpVariable %22 UniformConstant
                                           %47 = OpTypeRuntimeArray %6
                                           %48 = OpTypeStruct %47
                                           %49 = OpTypePointer Uniform %48
                                           %50 = OpVariable %49 Uniform
                                           %53 = OpConstant %6 1
                                           %56 = OpConstant %6 16
                                           ${DECLARATIONS:default=}
                                           %70 = OpTypePointer Uniform %6
                                           %4 = OpFunction %2 None %3
                                           %5 = OpLabel
                                           %9 = OpVariable %8 Function
                                           %20 = OpVariable %19 Function
                                           %15 = OpLoad %11 %13
                                           %16 = OpVectorShuffle %14 %15 %15 0 1
                                           %17 = OpExtInst %14 %1 Trunc %16
                                           %18 = OpConvertFToU %7 %17
                                           OpStore %9 %18
                                           %24 = OpLoad %21 %23
                                           %30 = OpImageRead %29 %24 %28
                                           %32 = OpCompositeExtract %6 %30 0
                                           %35 = OpLoad %21 %34
                                           %36 = OpImageRead %29 %35 %28
                                           %37 = OpCompositeExtract %6 %36 0
                                           %38 = OpIMul %6 %33 %37
                                           %39 = OpIAdd %6 %32 %38
                                           %42 = OpLoad %21 %41
                                           %43 = OpImageRead %29 %42 %28
                                           %44 = OpCompositeExtract %6 %43 0
                                           %45 = OpIMul %6 %40 %44
                                           %46 = OpIAdd %6 %39 %45
                                           OpStore %20 %46
                                           %51 = OpAccessChain %19 %9 %31
                                           %52 = OpLoad %6 %51
                                           %54 = OpAccessChain %19 %9 %53
                                           %55 = OpLoad %6 %54
                                           %57 = OpIMul %6 %55 %56
                                           %58 = OpIAdd %6 %52 %57
                                           %59 = OpLoad %6 %20
                                           ${OPERATIONS:default=}
                                           %71 = OpAccessChain %70 %50 %26 %58
                                           OpStore %71 ${RESULT_ID:default=%59}
                                           OpReturn
                                           OpFunctionEnd)");

        using SpecMap = std::map<std::string, std::string>;
        const SpecMap specializationMap{{"DECORATIONS", "OpDecorate %62 DescriptorSet 0\n"
                                                        "OpDecorate %62 Binding 3\n"},
                                        {"DECLARATIONS", "%60 = OpTypeImage %10 SubpassData 0 0 0 2 Unknown\n"
                                                         "%61 = OpTypePointer UniformConstant %60\n"
                                                         "%62 = OpVariable %61 UniformConstant\n"
                                                         "%66 = OpConstant %10 1000\n"},
                                        {"OPERATIONS", "%63 = OpLoad %60 %62\n"
                                                       "%64 = OpImageRead %11 %63 %28\n"
                                                       "%65 = OpCompositeExtract %10 %64 0\n"
                                                       "%67 = OpFMul %10 %65 %66\n"
                                                       "%68 = OpConvertFToU %6 %67\n"
                                                       "%69 = OpIAdd %6 %59 %68\n"},
                                        {"RESULT_ID", "%69"}};
        const SpecMap noDepthSpecializationMap; // use default values

        auto &spirv = programCollection.spirvAsmSources;
        spirv.add("frag1") << fragTemplate.specialize(specializationMap);
        spirv.add("frag1_no_ds") << fragTemplate.specialize(noDepthSpecializationMap);
    }
    else if ((m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_SAME_INDEX) ||
             (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_LARGE_INDEX))
    {
        bool useLargeIndex       = (m_testType == TestType::DEPTH_STENCIL_MAPPING_TO_LARGE_INDEX);
        std::string depthIndex   = useLargeIndex ? "20" : "2";
        std::string stencilIndex = useLargeIndex ? "21" : "2";

        std::stringstream fragSrc;
        fragSrc << "#version 450\n"
                   "layout(input_attachment_index = 0, binding = 0) uniform usubpassInput inColor0;\n"
                   "layout(input_attachment_index = 1, binding = 1) uniform usubpassInput inColor1;\n"
                   "layout(input_attachment_index = "
                << depthIndex
                << ", binding = 2) uniform  subpassInput inDepth;\n"
                   "layout(input_attachment_index = "
                << stencilIndex
                << ", binding = 3) uniform usubpassInput inStencil;\n"
                   "layout(set=1, binding=0, std430) writeonly buffer Output\n{\n"
                   "  uint v[];\n"
                   "} outBuffer;\n"
                   "void main()\n{\n"
                   "  const uvec2 i = uvec2(trunc(gl_FragCoord.xy));\n"
                   "  outBuffer.v[i.x+i.y*16] = uint(subpassLoad(inDepth).x * 1000) + subpassLoad(inStencil).x;\n"
                   "}\n";
        glslSources.add("frag0") << glu::FragmentSource(generateWriteFragSource(2));
        glslSources.add("frag1") << glu::FragmentSource(fragSrc.str());
    }
    else if (m_testType == TestType::MAPPING_NOT_AFFECTING_BLEND_STATE)
    {
        std::string fragSrc("#version 450\n"
                            "layout(location = 0) out vec4 outColor0;\n"
                            "layout(location = 1) out vec4 outColor1;\n"
                            "layout(location = 2) out vec4 outColor2;\n"
                            "layout(location = 3) out vec4 outColor3;\n"
                            "void main()\n{\n"
                            "  if (gl_FragCoord.x > 8.0)\n"
                            "    discard;\n"
                            "  outColor0 = vec4(0.6, 0.8, 0.9, 0.2);\n" // used for attachment 1
                            "  outColor1 = vec4(0.6, 0.4, 0.2, 0.6);\n" // used for attachment 3
                            "  outColor2 = vec4(0.1, 0.3, 0.6, 0.2);\n" // used for attachment 2
                            "  outColor3 = vec4(0.0, 0.6, 0.4, 0.8);\n" // used for attachment 0
                            "}\n");
        glslSources.add("frag") << glu::FragmentSource(fragSrc);
    }
    else if (m_testType == TestType::INTERACTION_WITH_GRAPHICS_PIPELINE_LIBRARY)
    {
        std::string fragSrc("#version 450\n"
                            "layout(input_attachment_index = 0, binding = 0) uniform subpassInput inColor0;\n"
                            "layout(input_attachment_index = 1, binding = 1) uniform subpassInput inColor1;\n"
                            "layout(input_attachment_index = 2, binding = 2) uniform subpassInput inColor2;\n"
                            "layout(location = 3) out vec4 outColor;\n"
                            "void main()\n{\n"
                            "  outColor = subpassLoad(inColor0) + subpassLoad(inColor2);\n"
                            "}\n");
        glslSources.add("frag") << glu::FragmentSource(fragSrc);
    }
    else if (isInteractionWithShaderObjOrRemapSingle(m_testType))
    {
        std::string fragSrc("#version 450\n"
                            "layout(location = 0) out vec4 outColor0;\n"
                            "layout(location = 1) out vec4 outColor1;\n"
                            "layout(location = 2) out vec4 outColor2;\n"
                            "void main()\n{\n"
                            "  outColor0 = vec4(1.0, 0.0, 1.0, 1.0);\n"
                            "  outColor1 = vec4(1.0, 1.0, 0.0, 1.0);\n"
                            "  outColor2 = vec4(0.0, 1.0, 1.0, 1.0);\n"
                            "}\n");
        glslSources.add("frag") << glu::FragmentSource(fragSrc);
    }
    else if (m_testType == TestType::FEEDBACK_LOOP || m_testType == TestType::FEEDBACK_LOOP_ESO)
    {
        std::string fragSrc("#version 450\n"
                            "layout(input_attachment_index = 0, binding = 0) uniform subpassInput inColor;\n"
                            "layout(location = 0) out vec4 outColor;\n"
                            "void main()\n{\n"
                            "  vec2 uvNormalized = gl_FragCoord.xy / vec2(1024);\n"
                            "  vec4 color = subpassLoad(inColor);\n"
                            // add or substract depending on value in inColor
                            "  vec4 select = step(vec4(0.5), color);\n"
                            "  color += mix(vec4(0.2), vec4(-0.2), select);\n"
                            "  outColor = color;\n"
                            "}\n");
        glslSources.add("frag") << glu::FragmentSource(fragSrc);
    }
    else if (m_testType == TestType::FEEDBACK_LOOP_MSAA)
    {
        std::string fragSrc("#version 450\n"
                            "layout(input_attachment_index = 0, binding = 0) uniform subpassInputMS inColor;\n"
                            "layout(location = 0) out vec4 outColor;\n"
                            "void main()\n{\n"
                            "  vec2 uvNormalized = gl_FragCoord.xy / vec2(1024);\n"
                            "  vec4 color = subpassLoad(inColor, gl_SampleID);\n"
                            // add or substract depending on value in inColor
                            "  vec4 select = step(vec4(0.5), color);\n"
                            "  color += mix(vec4(0.2), vec4(-0.2), select);\n"
                            "  outColor = color;\n"
                            "}\n");
        glslSources.add("frag") << glu::FragmentSource(fragSrc);

        std::string fragInitSrc("#version 450\n"
                                "layout(set=0, binding=0, std430) readonly buffer Input\n{\n"
                                "  uint v[];\n"
                                "} inBuffer;\n"
                                "layout(location = 0) out vec4 outColor;\n"
                                "void main()\n{\n"
                                "  uint index = uint(gl_FragCoord.y) * 1024 + uint(gl_FragCoord.x);\n"
                                "  outColor = unpackUnorm4x8(inBuffer.v[index]);\n"
                                "}\n");
        glslSources.add("frag_init") << glu::FragmentSource(fragInitSrc);
    }
    else if (m_testType == TestType::FRAG_SHADER_ONLY_COLOR)
    {
        std::string fragSrc0("#version 450\n"
                             "layout(location = 0) out uint outColor0;\n"
                             "layout(location = 1) out uint outColor1;\n"
                             "layout(location = 2) out uint outColor2;\n"
                             "void main()\n{\n"
                             "  outColor0 = 1u;\n"
                             "  outColor1 = 10u;\n"
                             "  outColor2 = 100u;\n"
                             "}\n");
        glslSources.add("frag0") << glu::FragmentSource(fragSrc0);

        std::string fragSrc1("#version 450\n"
                             "layout(input_attachment_index = 0, binding = 0) uniform usubpassInput inColor0;\n"
                             "layout(input_attachment_index = 1, binding = 1) uniform usubpassInput inColor1;\n"
                             "layout(input_attachment_index = 2, binding = 2) uniform usubpassInput inColor2;\n"
                             "layout(location = 0) out uint outColor;\n"
                             "void main()\n{\n"
                             "  outColor = 1u * subpassLoad(inColor0).x +\n"
                             "             2u * subpassLoad(inColor1).x +\n"
                             "             3u * subpassLoad(inColor2).x;\n"
                             "}\n");
        glslSources.add("frag1") << glu::FragmentSource(fragSrc1);
    }

    if ((m_testType == TestType::MAX_INPUT_ATTACHMENTS) ||
        (m_testType == TestType::MAX_ATTACHMENTS_REMAPPED_REPEATEDLY))
    {
        // generate fragment shaders for all posible number of input attachments;
        // during test execution proper shader will be picked
        for (uint32_t inputAttachmentCount : inputAttachmentsPossibleValues)
        {
            std::string name = std::string("frag1_") + std::to_string(inputAttachmentCount);
            glslSources.add(name) << glu::FragmentSource(generateReadFragSource(inputAttachmentCount));
            glslSources.add(name + "_no_ds")
                << glu::FragmentSource(generateReadFragSource(inputAttachmentCount, false, false));
        }
    }
}

TestInstance *LocalReadTestCase::createInstance(Context &context) const
{
    if (m_testType == TestType::MAPPING_NOT_AFFECTING_BLEND_STATE)
        return new MappingWithBlendStateTestInstance(context, m_testType, m_groupParams);
    if (m_testType == TestType::INTERACTION_WITH_GRAPHICS_PIPELINE_LIBRARY)
        return new MappingWithGraphicsPipelineLibraryTestInstance(context, m_testType, m_groupParams);
    if (m_testType == TestType::FEEDBACK_LOOP || m_testType == TestType::FEEDBACK_LOOP_ESO ||
        m_testType == TestType::FEEDBACK_LOOP_MSAA)
        return new FeedbackLoopTestInstance(context, m_testType, m_groupParams);
    if (m_testType == TestType::FRAG_SHADER_ONLY_COLOR)
        return new FragShaderOnlyColorTestInstance(context, m_groupParams);

    if (isInteractionWithShaderObjOrRemapSingle(m_testType))
        return new MappingWithShaderObjectOrSingleAttachmentTestInstance(context, m_testType, m_groupParams);

    return new BasicLocalReadTestInstance(context, m_testType, m_groupParams);
}

class NullAttachmentLocationsTestInstance : public TestInstance
{
public:
    NullAttachmentLocationsTestInstance(Context &ctx, const bool commandMode, const bool nullAfterRemap,
                                        const bool nullBeforeIdentity,
                                        const PipelineConstructionType pipelineConstructionType);
    virtual ~NullAttachmentLocationsTestInstance(void) = default;
    tcu::TestStatus iterate(void);

private:
    const bool m_commandMode;
    const bool m_nullAfterRemap;
    const bool m_nullBeforeIdentity;
    const PipelineConstructionType m_pipelineConstructionType;
};

NullAttachmentLocationsTestInstance::NullAttachmentLocationsTestInstance(
    Context &ctx, const bool commandMode, const bool nullAfterRemap, const bool nullBeforeIdentity,
    const PipelineConstructionType pipelineConstructionType)
    : TestInstance(ctx)
    , m_commandMode(commandMode)
    , m_nullAfterRemap(nullAfterRemap)
    , m_nullBeforeIdentity(nullBeforeIdentity)
    , m_pipelineConstructionType(pipelineConstructionType)
{
}

class NullAttachmentLocationsTestCase : public TestCase
{
public:
    NullAttachmentLocationsTestCase(tcu::TestContext &ctx, const std::string &name, const bool commandMode,
                                    const bool nullAfterRemap, const bool nullBeforeIdentity,
                                    const PipelineConstructionType pipelineConstructionType);
    virtual ~NullAttachmentLocationsTestCase(void) = default;
    virtual void checkSupport(Context &context) const;
    virtual void initPrograms(SourceCollections &programCollection) const;
    virtual TestInstance *createInstance(Context &context) const;

private:
    const bool m_commandMode;
    const bool m_nullAfterRemap;
    const bool m_nullBeforeIdentity;
    const PipelineConstructionType m_pipelineConstructionType;
};

NullAttachmentLocationsTestCase::NullAttachmentLocationsTestCase(
    tcu::TestContext &ctx, const std::string &name, const bool commandMode, const bool nullAfterRemap,
    const bool nullBeforeIdentity, const PipelineConstructionType pipelineConstructionType)
    : TestCase(ctx, name)
    , m_commandMode(commandMode)
    , m_nullAfterRemap(nullAfterRemap)
    , m_nullBeforeIdentity(nullBeforeIdentity)
    , m_pipelineConstructionType(pipelineConstructionType)
{
}

void NullAttachmentLocationsTestCase::checkSupport(Context &context) const
{
    context.requireDeviceFunctionality("VK_KHR_dynamic_rendering_local_read");
    checkPipelineConstructionRequirements(context.getInstanceInterface(), context.getPhysicalDevice(),
                                          m_pipelineConstructionType);
}

void NullAttachmentLocationsTestCase::initPrograms(SourceCollections &programCollection) const
{
    std::ostringstream vert;
    {
        vert << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
             << "void main (void)\n"
             << "{\n"
             << "  const float x = (-1.0+2.0*((gl_VertexIndex & 2)>>1));\n"
             << "  const float y = ( 1.0-2.0* (gl_VertexIndex % 2));\n"
             << "  gl_Position = vec4(x, y, 1.0, 1.0);\n"
             << "}\n";
    }
    programCollection.glslSources.add("vert") << glu::VertexSource(vert.str());

    std::ostringstream frag;
    {
        frag << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
             << "layout(location=0) out vec4 outColor0;\n"
             << "layout(location=1) out vec4 outColor1;\n"
             << "layout(location=2) out vec4 outColor2;\n"
             << "layout(location=3) out vec4 outColor3;\n"
             << "\n"
             << "void main() {\n"
             << "    outColor0 = vec4(1.0f, 0.0f, 0.0f, 1.0f); // red\n"
             << "    outColor1 = vec4(0.0f, 0.0f, 1.0f, 1.0f); // blue\n"
             << "    outColor2 = vec4(0.0f, 1.0f, 0.0f, 1.0f); // green\n"
             << "    outColor3 = vec4(0.5f, 0.5f, 0.5f, 1.0f); // gray\n"
             << "}\n";
    }
    programCollection.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

TestInstance *NullAttachmentLocationsTestCase::createInstance(Context &context) const
{
    return new NullAttachmentLocationsTestInstance(context, m_commandMode, m_nullAfterRemap, m_nullBeforeIdentity,
                                                   m_pipelineConstructionType);
}

VkRenderingAttachmentInfo makeDynamicRenderingAttachmentInfo(const VkClearValue &clearValue,
                                                             const VkImageView colorImageView = VK_NULL_HANDLE)
{
    const VkRenderingAttachmentInfo dynRenderingAttachmentInfo = {
        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR, // VkStructureType sType;
        nullptr,                                         // const void* pNext;
        colorImageView,                                  // VkImageView imageView;
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,        // VkImageLayout imageLayout;
        VK_RESOLVE_MODE_NONE,                            // VkResolveModeFlagBits resolveMode;
        VK_NULL_HANDLE,                                  // VkImageView resolveImageView;
        VK_IMAGE_LAYOUT_UNDEFINED,                       // VkImageLayout resolveImageLayout;
        VK_ATTACHMENT_LOAD_OP_CLEAR,                     // VkAttachmentLoadOp loadOp;
        VK_ATTACHMENT_STORE_OP_STORE,                    // VkAttachmentStoreOp storeOp;
        clearValue                                       // VkClearValue clearValue;
    };
    return dynRenderingAttachmentInfo;
}

VkRenderingInfo makeDynamicRenderingInfo(const VkRect2D &renderArea, const uint32_t colorAttachmentCount,
                                         const VkRenderingAttachmentInfo *pColorAttachments)
{
    const VkRenderingInfo dynRenderingInfo = {
        VK_STRUCTURE_TYPE_RENDERING_INFO_KHR,
        nullptr,
        0u,                   // VkRenderingFlagsKHR flags;
        renderArea,           // VkRect2D renderArea;
        1u,                   // uint32_t layerCount;
        0u,                   // uint32_t viewMask;
        colorAttachmentCount, // uint32_t colorAttachmentCount;
        pColorAttachments,    // const VkRenderingAttachmentInfoKHR* pColorAttachments;
        nullptr,              // const VkRenderingAttachmentInfoKHR* pDepthAttachment;
        nullptr,              // const VkRenderingAttachmentInfoKHR* pStencilAttachment;
    };
    return dynRenderingInfo;
}

VkRenderingAttachmentLocationInfo makeDynamicRenderingAttachmentLocationInfo(
    const uint32_t colorAttachmentCount = 0u, const uint32_t *pColorAttachmentLocations = nullptr)
{
    const VkRenderingAttachmentLocationInfo dynRenderingAttachmentLocationInfo = {
        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_LOCATION_INFO_KHR, nullptr, colorAttachmentCount,
        pColorAttachmentLocations};

    return dynRenderingAttachmentLocationInfo;
}

VkPipelineRenderingCreateInfo makeDynamicRenderingCreateInfo(
    uint32_t colorAttachmentCount, const VkFormat *colorImageFormats,
    const VkRenderingAttachmentLocationInfo *dynRenderingAttachmentLocationInfo)
{
    const VkPipelineRenderingCreateInfo dynRenderingCreateInfo = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR,
                                                                  dynRenderingAttachmentLocationInfo,
                                                                  0u,
                                                                  colorAttachmentCount,
                                                                  colorImageFormats,
                                                                  VK_FORMAT_UNDEFINED,
                                                                  VK_FORMAT_UNDEFINED};
    return dynRenderingCreateInfo;
}

tcu::TestStatus NullAttachmentLocationsTestInstance::iterate(void)
{
    const InstanceInterface &vki          = m_context.getInstanceInterface();
    const VkPhysicalDevice physicalDevice = m_context.getPhysicalDevice();
    const DeviceInterface &vkd            = m_context.getDeviceInterface();
    const VkDevice device                 = m_context.getDevice();
    const auto &deviceExtensions          = m_context.getDeviceExtensions();
    const uint32_t queueFamilyIdx         = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue                   = m_context.getUniversalQueue();
    Allocator &alloc                      = m_context.getDefaultAllocator();

    const uint32_t renderSize              = 16u;
    const VkRect2D renderArea              = makeRect2D(renderSize, renderSize);
    const uint32_t colorAttachmentCount    = 4u;
    const VkFormat colorImageFormat        = VK_FORMAT_R8G8B8A8_UNORM;
    const tcu::TextureFormat textureFormat = mapVkFormat(colorImageFormat);

    const VkClearValue clearValue = makeClearValueColor(tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f));

    const auto colorAttachment = makeDynamicRenderingAttachmentInfo(clearValue);

    const auto colorSRR = makeDefaultImageSubresourceRange();

    VkImageMemoryBarrier colorImageBarrier =
        makeImageMemoryBarrier(0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_NULL_HANDLE, colorSRR);

    const VkDeviceSize outputBufferSize = (VkDeviceSize)renderSize * renderSize * tcu::getPixelSize(textureFormat);
    const VkBufferCreateInfo outputBufferInfo =
        makeBufferCreateInfo(outputBufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    std::vector<ImageWithMemorySp> images(colorAttachmentCount, ImageWithMemorySp());
    std::vector<VkImageViewSp> imageViews(colorAttachmentCount, VkImageViewSp());
    std::vector<VkFormat> colorImageFormats(colorAttachmentCount, colorImageFormat);
    std::vector<VkRenderingAttachmentInfo> dynRenderingColorAttachmentInfos(colorAttachmentCount, colorAttachment);
    std::vector<VkImageMemoryBarrier> colorImageBarriers(colorAttachmentCount, colorImageBarrier);
    std::vector<BufferWithMemorySp> outputBuffers(colorAttachmentCount, BufferWithMemorySp());
    std::vector<uint32_t> nonIdentityColorAttachmentLocations(colorAttachmentCount);
    std::vector<uint32_t> identityColorAttachmentLocations(colorAttachmentCount);

    // Images and image views
    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        images[i]     = createImage(m_context, renderSize, colorImageFormats[i],
                                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        imageViews[i] = VkImageViewSp(new vk::Move<VkImageView>(
            makeImageView(vkd, device, **images[i], VK_IMAGE_VIEW_TYPE_2D, colorImageFormats[i], colorSRR)));

        dynRenderingColorAttachmentInfos[i].imageView  = **imageViews[i];
        dynRenderingColorAttachmentInfos[i].clearValue = clearValue;
        colorImageBarriers[i].image                    = **images[i];

        outputBuffers[i] = BufferWithMemorySp(
            new BufferWithMemory(vkd, device, alloc, outputBufferInfo, MemoryRequirement::HostVisible));
        nonIdentityColorAttachmentLocations[i] = (colorAttachmentCount - 1) - i;
        identityColorAttachmentLocations[i]    = i;
    }

    const PipelineLayoutWrapper pipelineLayout(m_pipelineConstructionType, vkd, device);
    ShaderWrapper vertShader(vkd, device, m_context.getBinaryCollection().get("vert"));
    ShaderWrapper fragShader(vkd, device, m_context.getBinaryCollection().get("frag"));

    // Dynamic rendering info
    const auto dynRenderingInfo = makeDynamicRenderingInfo(renderArea, de::sizeU32(dynRenderingColorAttachmentInfos),
                                                           de::dataOrNull(dynRenderingColorAttachmentInfos));

    // Dynamic rendering attachment with non-identity mapping location info
    const auto identityDynRenderingAttachmentLocationInfo = makeDynamicRenderingAttachmentLocationInfo(
        colorAttachmentCount, de::dataOrNull(identityColorAttachmentLocations));

    // Dynamic rendering attachment with non-identity mapping location info
    auto nonIdentityDynRenderingAttachmentLocationInfo = makeDynamicRenderingAttachmentLocationInfo(
        colorAttachmentCount, de::dataOrNull(nonIdentityColorAttachmentLocations));

    // Empty dynamic rendering attachment location info
    auto emptyDynRenderingAttachmentLocationInfo = makeDynamicRenderingAttachmentLocationInfo(colorAttachmentCount);

    const bool withLocationInfo = !m_commandMode;
    // Dynamic rendering pipeline info
    auto dynRenderingCreateInfo =
        makeDynamicRenderingCreateInfo(colorAttachmentCount, de::dataOrNull(colorImageFormats), nullptr);

    // Pipeline
    const std::vector<VkViewport> viewports{makeViewport(renderSize, renderSize)};
    const std::vector<VkRect2D> scissors{renderArea};
    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    const VkPipelineColorBlendAttachmentState colorBlendAttachmentState = {0,
                                                                           VK_BLEND_FACTOR_ZERO,
                                                                           VK_BLEND_FACTOR_ZERO,
                                                                           VK_BLEND_OP_ADD,
                                                                           VK_BLEND_FACTOR_ZERO,
                                                                           VK_BLEND_FACTOR_ZERO,
                                                                           VK_BLEND_OP_ADD,
                                                                           0xf};

    std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachmentStates(colorAttachmentCount,
                                                                                colorBlendAttachmentState);
    VkPipelineColorBlendStateCreateInfo colorBlendStateCreateInfo = initVulkanStructure();
    colorBlendStateCreateInfo.attachmentCount                     = de::sizeU32(colorBlendAttachmentStates);
    colorBlendStateCreateInfo.pAttachments                        = de::dataOrNull(colorBlendAttachmentStates);

    GraphicsPipelineWrapper graphicsPipeline(vki, vkd, physicalDevice, device, deviceExtensions,
                                             m_pipelineConstructionType);
    graphicsPipeline.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
        .setDefaultRasterizationState()
        .setDefaultDepthStencilState()
        .setDefaultMultisampleState()
        .setMonolithicPipelineLayout(pipelineLayout)
        .setupVertexInputState(&vertexInputState)
        .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, VK_NULL_HANDLE, 0u, vertShader, 0, {},
                                          {}, {}, 0, nullptr, &dynRenderingCreateInfo)
        .setupFragmentShaderState(pipelineLayout, VK_NULL_HANDLE, 0u, fragShader)
        .setupFragmentOutputState(VK_NULL_HANDLE, 0u, &colorBlendStateCreateInfo, nullptr, VK_NULL_HANDLE, nullptr,
                                  withLocationInfo ? &emptyDynRenderingAttachmentLocationInfo : nullptr)
        .buildPipeline();

    GraphicsPipelineWrapper altPipeline(vki, vkd, physicalDevice, device, deviceExtensions, m_pipelineConstructionType);
    if (m_nullAfterRemap)
    {
        altPipeline.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
            .setDefaultRasterizationState()
            .setDefaultDepthStencilState()
            .setDefaultMultisampleState()
            .setMonolithicPipelineLayout(pipelineLayout)
            .setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, VK_NULL_HANDLE, 0u, vertShader, 0,
                                              {}, {}, {}, 0, nullptr, &dynRenderingCreateInfo)
            .setupFragmentShaderState(pipelineLayout, VK_NULL_HANDLE, 0u, fragShader)
            .setupFragmentOutputState(VK_NULL_HANDLE, 0u, &colorBlendStateCreateInfo, nullptr, VK_NULL_HANDLE, nullptr,
                                      &nonIdentityDynRenderingAttachmentLocationInfo)
            .buildPipeline();
    }

    // Command buffer
    const auto cmdPool =
        createCommandPool(vkd, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIdx);
    const auto cmdBufferPtr = allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    const auto cmdBuffer    = *cmdBufferPtr;

    beginCommandBuffer(vkd, cmdBuffer);

    vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_NONE, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u, 0u, 0u,
                           0u, 0u, colorAttachmentCount, de::dataOrNull(colorImageBarriers));

    vkd.cmdBeginRendering(cmdBuffer, &dynRenderingInfo);

    if (m_commandMode)
    {
        if (m_nullAfterRemap)
        {
            vkd.cmdSetRenderingAttachmentLocations(cmdBuffer, &nonIdentityDynRenderingAttachmentLocationInfo);
            altPipeline.bind(cmdBuffer);
            vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
        }

        vkd.cmdSetRenderingAttachmentLocations(cmdBuffer, &emptyDynRenderingAttachmentLocationInfo);
    }
    else
    {
        if (m_nullBeforeIdentity)
            vkd.cmdSetRenderingAttachmentLocations(cmdBuffer, &identityDynRenderingAttachmentLocationInfo);
    }

    graphicsPipeline.bind(cmdBuffer);
    vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);

    vkd.cmdEndRendering(cmdBuffer);

    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        colorImageBarriers[i].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        colorImageBarriers[i].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        colorImageBarriers[i].oldLayout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorImageBarriers[i].newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    }
    vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u,
                           0u, 0u, 0u, 0u, colorAttachmentCount, de::dataOrNull(colorImageBarriers));

    const VkImageSubresourceLayers colorSL = makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const VkBufferImageCopy copyRegion     = makeBufferImageCopy({renderSize, renderSize, 1u}, colorSL);
    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
        vkd.cmdCopyImageToBuffer(cmdBuffer, **images[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, **outputBuffers[i], 1u,
                                 &copyRegion);

    endCommandBuffer(vkd, cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, cmdBuffer);

    // Verification
    const std::vector<tcu::Vec4> expectedColors = {tcu::RGBA::red().toVec(), tcu::RGBA::blue().toVec(),
                                                   tcu::RGBA::green().toVec(), tcu::RGBA::gray().toVec()};

    const tcu::Vec4 threshold(0.005f);

    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        auto &allocation = outputBuffers[i]->getAllocation();
        invalidateAlloc(vkd, device, allocation);

        tcu::TextureLevel textureLevel(textureFormat, renderSize, renderSize, 1u);
        const tcu::PixelBufferAccess expectedImage = textureLevel.getAccess();
        tcu::clear(expectedImage, expectedColors[i]);

        tcu::ConstPixelBufferAccess resultImage(textureFormat, renderSize, renderSize, 1u, allocation.getHostPtr());

        const std::string imageSetDesc = "Image comparison " + de::toString(i);

        if (!tcu::floatThresholdCompare(m_context.getTestContext().getLog(), "Image comparison", imageSetDesc.c_str(),
                                        expectedImage, resultImage, threshold, tcu::COMPARE_LOG_ON_ERROR))
            return tcu::TestStatus::fail("Fail");
    }

    return tcu::TestStatus::pass("Pass");
}

// Clear of half of the attachments after the draw
enum class RemapClearType
{
    NONE = 0,
    CLEAR,
    CONDITIONAL_CLEAR,          // Clear inside a conditional rendering block with a non-zero condition
    CONDITIONAL_CLEAR_DISCARD,  // Same with a zero condition, so the clear must be discarded
    CONDITIONAL_CLEAR_INVERTED, // Same with a zero condition and the inverted flag, so the clear must happen
};

bool isConditionalClear(const RemapClearType clearType)
{
    return (clearType == RemapClearType::CONDITIONAL_CLEAR || clearType == RemapClearType::CONDITIONAL_CLEAR_DISCARD ||
            clearType == RemapClearType::CONDITIONAL_CLEAR_INVERTED);
}

// Whether the clear is expected to modify the attachments.
bool isClearExpected(const RemapClearType clearType)
{
    return (clearType != RemapClearType::NONE && clearType != RemapClearType::CONDITIONAL_CLEAR_DISCARD);
}

class RemapToHighLocationTestInstance : public TestInstance
{
public:
    RemapToHighLocationTestInstance(Context &ctx, const uint32_t numAttachments, const uint32_t firstRemapLocation,
                                    const RemapClearType clearType,
                                    const PipelineConstructionType pipelineConstructionType);
    virtual ~RemapToHighLocationTestInstance(void);
    tcu::TestStatus iterate(void);

private:
    const uint32_t m_numAttachments;
    const uint32_t m_firstRemapLocation;
    const RemapClearType m_clearType;
    const PipelineConstructionType m_pipelineConstructionType;
};

RemapToHighLocationTestInstance::RemapToHighLocationTestInstance(
    Context &ctx, const uint32_t numAttachments, const uint32_t firstRemapLocation, const RemapClearType clearType,
    const PipelineConstructionType pipelineConstructionType)
    : TestInstance(ctx)
    , m_numAttachments(numAttachments)
    , m_firstRemapLocation(firstRemapLocation)
    , m_clearType(clearType)
    , m_pipelineConstructionType(pipelineConstructionType)
{
}

RemapToHighLocationTestInstance::~RemapToHighLocationTestInstance(void)
{
}

class RemappingToHighLocationTestCase : public TestCase
{
public:
    RemappingToHighLocationTestCase(tcu::TestContext &ctx, const std::string &name, const uint32_t numAttachments,
                                    const uint32_t firstRemapLocation, const RemapClearType clearType,
                                    const PipelineConstructionType pipelineConstructionType);
    virtual ~RemappingToHighLocationTestCase(void);
    virtual void checkSupport(Context &context) const;
    virtual void initPrograms(SourceCollections &programCollection) const;
    virtual TestInstance *createInstance(Context &context) const;

private:
    const uint32_t m_numAttachments;
    const uint32_t m_firstRemapLocation;
    const RemapClearType m_clearType;
    const PipelineConstructionType m_pipelineConstructionType;
};

RemappingToHighLocationTestCase::RemappingToHighLocationTestCase(
    tcu::TestContext &ctx, const std::string &name, const uint32_t numAttachments, const uint32_t firstRemapLocation,
    const RemapClearType clearType, const PipelineConstructionType pipelineConstructionType)
    : TestCase(ctx, name)
    , m_numAttachments(numAttachments)
    , m_firstRemapLocation(firstRemapLocation)
    , m_clearType(clearType)
    , m_pipelineConstructionType(pipelineConstructionType)
{
}

RemappingToHighLocationTestCase::~RemappingToHighLocationTestCase(void)
{
}

void RemappingToHighLocationTestCase::checkSupport(Context &context) const
{
    context.requireDeviceFunctionality("VK_KHR_dynamic_rendering_local_read");
    if (isConditionalClear(m_clearType))
        context.requireDeviceFunctionality("VK_EXT_conditional_rendering");
    checkPipelineConstructionRequirements(context.getInstanceInterface(), context.getPhysicalDevice(),
                                          m_pipelineConstructionType);
}

void RemappingToHighLocationTestCase::initPrograms(SourceCollections &programCollection) const
{
    std::ostringstream vert;
    {
        vert << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
             << "void main (void)\n"
             << "{\n"
             << "  const float x = (-1.0+2.0*((gl_VertexIndex & 2)>>1));\n"
             << "  const float y = ( 1.0-2.0* (gl_VertexIndex % 2));\n"
             << "  gl_Position = vec4(x, y, 1.0, 1.0);\n"
             << "}\n";
    }
    programCollection.glslSources.add("vert") << glu::VertexSource(vert.str());

    std::ostringstream frag;
    {
        const std::string outColors[2] = {"vec4(0.0f, 1.0f, 0.0f, 1.0f)", "vec4(1.0f, 0.0f, 0.0f, 1.0f)"};

        frag << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n";

        for (uint32_t attIdx = 0u; attIdx < m_numAttachments; attIdx++)
        {
            const uint32_t locIdx = attIdx + m_firstRemapLocation;
            frag << "layout(location=" << locIdx << ") out vec4 outColor" << attIdx << ";\n";
        }

        frag << "\n"
             << "void main() {\n";

        for (uint32_t attIdx = 0u; attIdx < m_numAttachments; attIdx++)
        {
            frag << "    outColor" << attIdx << " = " << outColors[attIdx % 2] << ";\n";
        }

        frag << "}\n";
    }
    programCollection.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

TestInstance *RemappingToHighLocationTestCase::createInstance(Context &context) const
{
    return new RemapToHighLocationTestInstance(context, m_numAttachments, m_firstRemapLocation, m_clearType,
                                               m_pipelineConstructionType);
}

tcu::TestStatus RemapToHighLocationTestInstance::iterate(void)
{
    const InstanceInterface &vki          = m_context.getInstanceInterface();
    const VkPhysicalDevice physicalDevice = m_context.getPhysicalDevice();
    const DeviceInterface &vkd            = m_context.getDeviceInterface();
    const VkDevice device                 = m_context.getDevice();
    const auto &deviceExtensions          = m_context.getDeviceExtensions();
    const uint32_t queueFamilyIdx         = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue                   = m_context.getUniversalQueue();
    Allocator &alloc                      = m_context.getDefaultAllocator();

    const uint32_t renderSize              = 16u;
    const VkRect2D renderArea              = makeRect2D(renderSize, renderSize);
    const uint32_t colorAttachmentCount    = m_numAttachments;
    const VkFormat colorImageFormat        = VK_FORMAT_R8G8B8A8_UNORM;
    const tcu::TextureFormat textureFormat = mapVkFormat(colorImageFormat);

    const VkClearValue clearValue = makeClearValueColor(tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f));

    const auto colorAttachment = makeDynamicRenderingAttachmentInfo(clearValue);

    const auto colorSRR = makeDefaultImageSubresourceRange();

    VkImageMemoryBarrier colorImageBarrier =
        makeImageMemoryBarrier(0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_NULL_HANDLE, colorSRR);

    const VkDeviceSize outputBufferSize = (VkDeviceSize)renderSize * renderSize * tcu::getPixelSize(textureFormat);
    const VkBufferCreateInfo outputBufferInfo =
        makeBufferCreateInfo(outputBufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    std::vector<ImageWithMemorySp> images(colorAttachmentCount, ImageWithMemorySp());
    std::vector<VkImageViewSp> imageViews(colorAttachmentCount, VkImageViewSp());
    std::vector<VkFormat> colorImageFormats(colorAttachmentCount, colorImageFormat);
    std::vector<VkRenderingAttachmentInfo> dynRenderingColorAttachmentInfos(colorAttachmentCount, colorAttachment);
    std::vector<VkImageMemoryBarrier> colorImageBarriers(colorAttachmentCount, colorImageBarrier);
    std::vector<BufferWithMemorySp> outputBuffers(colorAttachmentCount, BufferWithMemorySp());
    std::vector<uint32_t> nonIdentityColorAttachmentLocations(colorAttachmentCount);
    std::vector<uint32_t> identityColorAttachmentLocations(colorAttachmentCount);

    // Images and image views
    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        images[i]     = createImage(m_context, renderSize, colorImageFormats[i],
                                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        imageViews[i] = VkImageViewSp(new vk::Move<VkImageView>(
            makeImageView(vkd, device, **images[i], VK_IMAGE_VIEW_TYPE_2D, colorImageFormats[i], colorSRR)));

        dynRenderingColorAttachmentInfos[i].imageView  = **imageViews[i];
        dynRenderingColorAttachmentInfos[i].clearValue = clearValue;
        colorImageBarriers[i].image                    = **images[i];

        outputBuffers[i] = BufferWithMemorySp(
            new BufferWithMemory(vkd, device, alloc, outputBufferInfo, MemoryRequirement::HostVisible));
        nonIdentityColorAttachmentLocations[i] = i + m_firstRemapLocation;
    }

    const PipelineLayoutWrapper pipelineLayout(m_pipelineConstructionType, vkd, device);
    ShaderWrapper vertShader(vkd, device, m_context.getBinaryCollection().get("vert"));
    ShaderWrapper fragShader(vkd, device, m_context.getBinaryCollection().get("frag"));

    // Dynamic rendering info
    const auto dynRenderingInfo = makeDynamicRenderingInfo(renderArea, de::sizeU32(dynRenderingColorAttachmentInfos),
                                                           de::dataOrNull(dynRenderingColorAttachmentInfos));

    // Dynamic rendering attachment with non-identity mapping location info
    auto nonIdentityDynRenderingAttachmentLocationInfo = makeDynamicRenderingAttachmentLocationInfo(
        colorAttachmentCount, de::dataOrNull(nonIdentityColorAttachmentLocations));

    // Dynamic rendering pipeline info
    auto dynRenderingCreateInfo =
        makeDynamicRenderingCreateInfo(colorAttachmentCount, de::dataOrNull(colorImageFormats), nullptr);

    // Pipeline
    const std::vector<VkViewport> viewports{makeViewport(renderSize, renderSize)};
    const std::vector<VkRect2D> scissors{renderArea};
    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    const VkPipelineColorBlendAttachmentState colorBlendAttachmentState = {0,
                                                                           VK_BLEND_FACTOR_ZERO,
                                                                           VK_BLEND_FACTOR_ZERO,
                                                                           VK_BLEND_OP_ADD,
                                                                           VK_BLEND_FACTOR_ZERO,
                                                                           VK_BLEND_FACTOR_ZERO,
                                                                           VK_BLEND_OP_ADD,
                                                                           0xf};

    std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachmentStates(colorAttachmentCount,
                                                                                colorBlendAttachmentState);
    VkPipelineColorBlendStateCreateInfo colorBlendStateCreateInfo = initVulkanStructure();
    colorBlendStateCreateInfo.attachmentCount                     = de::sizeU32(colorBlendAttachmentStates);
    colorBlendStateCreateInfo.pAttachments                        = de::dataOrNull(colorBlendAttachmentStates);

    GraphicsPipelineWrapper pipelineWrapper(vki, vkd, physicalDevice, device, deviceExtensions,
                                            m_pipelineConstructionType);
    pipelineWrapper.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
        .setDefaultRasterizationState()
        .setDefaultDepthStencilState()
        .setDefaultMultisampleState()
        .setMonolithicPipelineLayout(pipelineLayout)
        .setupVertexInputState(&vertexInputState)
        .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, VK_NULL_HANDLE, 0u, vertShader, 0, {},
                                          {}, {}, 0, nullptr, &dynRenderingCreateInfo)
        .setupFragmentShaderState(pipelineLayout, VK_NULL_HANDLE, 0u, fragShader)
        .setupFragmentOutputState(VK_NULL_HANDLE, 0u, &colorBlendStateCreateInfo, nullptr, VK_NULL_HANDLE, nullptr,
                                  &nonIdentityDynRenderingAttachmentLocationInfo)
        .buildPipeline();

    // Command buffer
    const auto cmdPool =
        createCommandPool(vkd, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIdx);
    const auto cmdBufferPtr = allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    const auto cmdBuffer    = *cmdBufferPtr;

    beginCommandBuffer(vkd, cmdBuffer);

    vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_NONE, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u, 0u, 0u,
                           0u, 0u, colorAttachmentCount, de::dataOrNull(colorImageBarriers));

    vkd.cmdBeginRendering(cmdBuffer, &dynRenderingInfo);

    pipelineWrapper.bind(cmdBuffer);

    vkd.cmdSetRenderingAttachmentLocations(cmdBuffer, &nonIdentityDynRenderingAttachmentLocationInfo);

    vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);

    const uint32_t clearOffset    = renderSize / 2u;
    const tcu::Vec4 clearColors[] = {tcu::RGBA::blue().toVec(), tcu::Vec4(1.0f, 1.0f, 0.0f, 1.0f)};
    const bool conditionalClear   = isConditionalClear(m_clearType);
    std::unique_ptr<BufferWithMemory> conditionBuffer;
    if (conditionalClear)
    {
        const uint32_t conditionValue = (m_clearType == RemapClearType::CONDITIONAL_CLEAR ? 1u : 0u);

        conditionBuffer = std::make_unique<BufferWithMemory>(
            vkd, device, alloc, makeBufferCreateInfo(sizeof(uint32_t), VK_BUFFER_USAGE_CONDITIONAL_RENDERING_BIT_EXT),
            HostIntent::W);
        conditionBuffer->writeData(&conditionValue, sizeof(conditionValue));

        VkConditionalRenderingBeginInfoEXT conditionalRenderingBeginInfo = initVulkanStructure();
        conditionalRenderingBeginInfo.buffer                             = **conditionBuffer;
        conditionalRenderingBeginInfo.flags =
            (m_clearType == RemapClearType::CONDITIONAL_CLEAR_INVERTED ?
                 static_cast<VkConditionalRenderingFlagsEXT>(VK_CONDITIONAL_RENDERING_INVERTED_BIT_EXT) :
                 0u);
        vkd.cmdBeginConditionalRenderingEXT(cmdBuffer, &conditionalRenderingBeginInfo);
    }

    if (m_clearType != RemapClearType::NONE)
    {
        std::vector<VkClearAttachment> clearAttachments;
        for (uint32_t i = 0; i < colorAttachmentCount; ++i)
            clearAttachments.push_back({VK_IMAGE_ASPECT_COLOR_BIT, i, makeClearValueColor(clearColors[i % 2])});

        const VkClearRect clearRect = {makeRect2D(clearOffset, 0, renderSize - clearOffset, renderSize), 0u, 1u};
        vkd.cmdClearAttachments(cmdBuffer, de::sizeU32(clearAttachments), de::dataOrNull(clearAttachments), 1u,
                                &clearRect);
    }

    if (conditionalClear)
        vkd.cmdEndConditionalRenderingEXT(cmdBuffer);

    vkd.cmdEndRendering(cmdBuffer);

    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        colorImageBarriers[i].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        colorImageBarriers[i].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        colorImageBarriers[i].oldLayout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorImageBarriers[i].newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    }
    vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u,
                           0u, 0u, 0u, 0u, colorAttachmentCount, de::dataOrNull(colorImageBarriers));

    const VkImageSubresourceLayers colorSL = makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const VkBufferImageCopy copyRegion     = makeBufferImageCopy({renderSize, renderSize, 1u}, colorSL);
    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
        vkd.cmdCopyImageToBuffer(cmdBuffer, **images[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, **outputBuffers[i], 1u,
                                 &copyRegion);

    endCommandBuffer(vkd, cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, cmdBuffer);

    // Verification
    const std::vector<tcu::Vec4> expectedColors = {tcu::RGBA::green().toVec(), tcu::RGBA::red().toVec()};

    const tcu::Vec4 threshold(0.005f);

    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        auto &allocation = outputBuffers[i]->getAllocation();
        invalidateAlloc(vkd, device, allocation);

        tcu::TextureLevel textureLevel(textureFormat, renderSize, renderSize, 1u);
        const tcu::PixelBufferAccess expectedImage = textureLevel.getAccess();
        tcu::clear(expectedImage, expectedColors[i % 2]);
        if (isClearExpected(m_clearType))
        {
            tcu::clear(tcu::getSubregion(expectedImage, clearOffset, 0, renderSize - clearOffset, renderSize),
                       clearColors[i % 2]);
        }

        tcu::ConstPixelBufferAccess resultImage(textureFormat, renderSize, renderSize, 1u, allocation.getHostPtr());

        const std::string imageSetDesc = "Image comparison " + de::toString(i);

        if (!tcu::floatThresholdCompare(m_context.getTestContext().getLog(), "Image comparison", imageSetDesc.c_str(),
                                        expectedImage, resultImage, threshold, tcu::COMPARE_LOG_RESULT))
            return tcu::TestStatus::fail("Fail");
    }

    return tcu::TestStatus::pass("Pass");
}

struct AttachmentMappingParams
{
    uint32_t pipelineMappingCount;
    uint32_t inputAttachmentCount;
    uint32_t attachmentCount;
    bool differentIndices;
};

class AttachmentMappingTestInstance : public TestInstance
{
public:
    AttachmentMappingTestInstance(Context &ctx, const AttachmentMappingParams &params)
        : TestInstance(ctx)
        , m_params(params)
    {
    }
    virtual ~AttachmentMappingTestInstance(void) = default;
    tcu::TestStatus iterate(void);

private:
    const AttachmentMappingParams m_params;
};

tcu::TestStatus AttachmentMappingTestInstance::iterate(void)
{
    const DeviceInterface &vkd    = m_context.getDeviceInterface();
    const VkDevice device         = m_context.getDevice();
    const uint32_t queueFamilyIdx = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue           = m_context.getUniversalQueue();
    Allocator &alloc              = m_context.getDefaultAllocator();
    tcu::TestLog &log             = m_context.getTestContext().getLog();

    const uint32_t renderSize              = 16u;
    const VkRect2D renderArea              = makeRect2D(renderSize, renderSize);
    const uint32_t colorAttachmentCount    = m_params.attachmentCount;
    const VkFormat colorImageFormat        = VK_FORMAT_R8G8B8A8_UNORM;
    const tcu::TextureFormat textureFormat = mapVkFormat(colorImageFormat);
    const VkImageSubresourceRange colorSRR = makeDefaultImageSubresourceRange();
    const VkClearValue clearValue          = makeClearValueColor(tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f));

    auto colorAttachment           = makeDynamicRenderingAttachmentInfo(clearValue);
    colorAttachment.imageLayout    = VK_IMAGE_LAYOUT_GENERAL;
    const uint32_t inputsCount     = m_params.inputAttachmentCount;
    const bool hasInputAttachments = inputsCount > 0;

    VkImageMemoryBarrier colorImageBarrier =
        makeImageMemoryBarrier(0, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                               VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_NULL_HANDLE, colorSRR);
    VkImageMemoryBarrier drawImageBarrier =
        makeImageMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT,
                               VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_NULL_HANDLE, colorSRR);

    const VkDeviceSize outputBufferSize = (VkDeviceSize)renderSize * renderSize * tcu::getPixelSize(textureFormat);
    const VkBufferCreateInfo outputBufferInfo =
        makeBufferCreateInfo(outputBufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    std::vector<ImageWithMemorySp> images(colorAttachmentCount, ImageWithMemorySp());
    std::vector<VkImageViewSp> imageViews(colorAttachmentCount, VkImageViewSp());
    std::vector<VkFormat> colorImageFormats(colorAttachmentCount, colorImageFormat);
    std::vector<VkRenderingAttachmentInfo> colorAttachments(colorAttachmentCount, colorAttachment);
    std::vector<VkImageMemoryBarrier> colorImageBarriers(colorAttachmentCount, colorImageBarrier);
    std::vector<VkImageMemoryBarrier> drawImageBarriers(colorAttachmentCount, drawImageBarrier);
    std::vector<BufferWithMemorySp> outputBuffers(colorAttachmentCount, BufferWithMemorySp());

    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        VkImageUsageFlags imageUsage =
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (hasInputAttachments)
            imageUsage |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
        images[i]     = createImage(m_context, renderSize, colorImageFormats[i], imageUsage);
        imageViews[i] = VkImageViewSp(new Move<VkImageView>(
            makeImageView(vkd, device, **images[i], VK_IMAGE_VIEW_TYPE_2D, colorImageFormats[i], colorSRR)));

        colorAttachments[i].imageView = **imageViews[i];
        if (i < inputsCount)
            colorAttachments[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        colorImageBarriers[i].image = **images[i];
        drawImageBarriers[i].image  = **images[i];

        outputBuffers[i] = BufferWithMemorySp(
            new BufferWithMemory(vkd, device, alloc, outputBufferInfo, MemoryRequirement::HostVisible));
    }

    std::vector<uint32_t> inputAttachmentIndices = {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u};
    if (m_params.pipelineMappingCount > 1u)
    {
        std::rotate(inputAttachmentIndices.begin(), inputAttachmentIndices.begin() + 1u,
                    inputAttachmentIndices.begin() + m_params.pipelineMappingCount);
    }

    VkRenderingInputAttachmentIndexInfo renderingInputAttachmentIndexInfo = initVulkanStructure();
    renderingInputAttachmentIndexInfo.colorAttachmentCount                = colorAttachmentCount;
    renderingInputAttachmentIndexInfo.pColorAttachmentInputIndices        = de::dataOrNull(inputAttachmentIndices);

    std::vector<uint32_t> inputAttachmentIndicesPipeline = inputAttachmentIndices;
    if (m_params.differentIndices)
    {
        // Shuffle indices that are not used by the shader
        std::vector<uint32_t> inputAttachmentIndexToColorAttachment(m_params.pipelineMappingCount);
        for (uint32_t colorIndex = 0u; colorIndex < m_params.pipelineMappingCount; ++colorIndex)
        {
            const uint32_t inputIndex                         = inputAttachmentIndices[colorIndex];
            inputAttachmentIndexToColorAttachment[inputIndex] = colorIndex;
        }

        const auto unusedInputAttachmentBegin =
            inputAttachmentIndexToColorAttachment.begin() + m_params.inputAttachmentCount;
        const auto unusedInputAttachmentEnd = inputAttachmentIndexToColorAttachment.end();
        if ((m_params.pipelineMappingCount - m_params.inputAttachmentCount) > 1u)
        {
            std::rotate(unusedInputAttachmentBegin, unusedInputAttachmentBegin + 1, unusedInputAttachmentEnd);
        }

        for (uint32_t inputIndex = 0u; inputIndex < m_params.pipelineMappingCount; ++inputIndex)
        {
            const uint32_t colorIndex                  = inputAttachmentIndexToColorAttachment[inputIndex];
            inputAttachmentIndicesPipeline[colorIndex] = inputIndex;
        }
    }

    std::vector<uint32_t> inputAttachmentImageIndices(inputsCount);
    for (uint32_t attachmentIndex = 0; attachmentIndex < colorAttachmentCount; ++attachmentIndex)
    {
        const uint32_t inputIndex = inputAttachmentIndices[attachmentIndex];
        if (inputIndex < inputsCount)
            inputAttachmentImageIndices[inputIndex] = attachmentIndex;
    }

    VkRenderingInputAttachmentIndexInfo pipelineInputAttachmentIndexInfo = initVulkanStructure();
    pipelineInputAttachmentIndexInfo.colorAttachmentCount                = colorAttachmentCount;
    pipelineInputAttachmentIndexInfo.pColorAttachmentInputIndices = de::dataOrNull(inputAttachmentIndicesPipeline);

    const auto descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
    Move<VkDescriptorPool> descriptorPool;
    DescriptorSetLayoutBuilder descriptorSetLayoutBuilder;
    Move<VkDescriptorSetLayout> descriptorSetLayout;
    Move<VkDescriptorSet> descriptorSet;
    DescriptorSetUpdateBuilder descriptorSetUpdateBuilder;

    if (hasInputAttachments)
    {

        descriptorPool = DescriptorPoolBuilder()
                             .addType(descriptorType, inputsCount)
                             .build(vkd, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1);
        for (uint32_t i = 0; i < inputsCount; ++i)
            descriptorSetLayoutBuilder.addSingleBinding(descriptorType, VK_SHADER_STAGE_FRAGMENT_BIT);
        descriptorSetLayout = descriptorSetLayoutBuilder.build(vkd, device);
        descriptorSet       = makeDescriptorSet(vkd, device, *descriptorPool, *descriptorSetLayout);
        auto di             = makeDescriptorImageInfo(VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL);
        for (uint32_t i = 0; i < inputsCount; ++i)
        {
            di.imageView = **imageViews[inputAttachmentImageIndices[i]];
            descriptorSetUpdateBuilder.writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(i),
                                                   descriptorType, &di);
        }
        descriptorSetUpdateBuilder.update(vkd, device);
    }

    const auto pipelineLayout =
        hasInputAttachments ? makePipelineLayout(vkd, device, *descriptorSetLayout) : makePipelineLayout(vkd, device);
    const auto vertShaderModule  = createShaderModule(vkd, device, m_context.getBinaryCollection().get("vert"));
    const auto frag0ShaderModule = createShaderModule(vkd, device, m_context.getBinaryCollection().get("frag0"));

    auto dynRenderingInfo =
        makeDynamicRenderingInfo(renderArea, de::sizeU32(colorAttachments), de::dataOrNull(colorAttachments));

    auto dynRenderingCreateInfo =
        makeDynamicRenderingCreateInfo(colorAttachmentCount, de::dataOrNull(colorImageFormats), nullptr);

    const std::vector<VkViewport> viewports{makeViewport(renderSize, renderSize)};
    const std::vector<VkRect2D> scissors{renderArea};
    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    const VkPipelineColorBlendAttachmentState colorBlendAttachmentState = {0,
                                                                           VK_BLEND_FACTOR_ZERO,
                                                                           VK_BLEND_FACTOR_ZERO,
                                                                           VK_BLEND_OP_ADD,
                                                                           VK_BLEND_FACTOR_ZERO,
                                                                           VK_BLEND_FACTOR_ZERO,
                                                                           VK_BLEND_OP_ADD,
                                                                           0xf};
    std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachmentStates(colorAttachmentCount,
                                                                                colorBlendAttachmentState);
    VkPipelineColorBlendStateCreateInfo colorBlendStateCreateInfo = initVulkanStructure();
    colorBlendStateCreateInfo.attachmentCount                     = de::sizeU32(colorBlendAttachmentStates);
    colorBlendStateCreateInfo.pAttachments                        = de::dataOrNull(colorBlendAttachmentStates);

    if (!hasInputAttachments)
        dynRenderingCreateInfo.pNext = &pipelineInputAttachmentIndexInfo;

    Move<VkPipeline> graphicsPipeline0 = makeGraphicsPipeline(
        vkd, device, *pipelineLayout, *vertShaderModule, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
        *frag0ShaderModule, VK_NULL_HANDLE, viewports, scissors, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 0, 0,
        &vertexInputState, nullptr, nullptr, nullptr, &colorBlendStateCreateInfo, nullptr, &dynRenderingCreateInfo);

    Move<VkPipeline> graphicsPipeline1;
    if (hasInputAttachments)
    {
        dynRenderingCreateInfo.pNext = &pipelineInputAttachmentIndexInfo;
        const auto frag1ShaderModule = createShaderModule(vkd, device, m_context.getBinaryCollection().get("frag1"));
        graphicsPipeline1            = makeGraphicsPipeline(
            vkd, device, *pipelineLayout, *vertShaderModule, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
            *frag1ShaderModule, VK_NULL_HANDLE, viewports, scissors, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 0, 0,
            &vertexInputState, nullptr, nullptr, nullptr, &colorBlendStateCreateInfo, nullptr, &dynRenderingCreateInfo);
    }

    const auto cmdPool =
        createCommandPool(vkd, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIdx);
    const auto cmdBufferPtr = allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    const auto cmdBuffer    = *cmdBufferPtr;

    beginCommandBuffer(vkd, cmdBuffer);

    vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_NONE, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u, 0u,
                           NULL, 0u, NULL, colorAttachmentCount, de::dataOrNull(colorImageBarriers));

    vkd.cmdBeginRendering(cmdBuffer, &dynRenderingInfo);

    if (!hasInputAttachments)
    {
        vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *graphicsPipeline0);
        vkd.cmdSetRenderingInputAttachmentIndices(cmdBuffer, &renderingInputAttachmentIndexInfo);
        vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
    }
    else
    {
        vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *graphicsPipeline0);
        vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
        vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 0u, NULL, 0u, NULL,
                               colorAttachmentCount, de::dataOrNull(drawImageBarriers));

        vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *graphicsPipeline1);
        vkd.cmdSetRenderingInputAttachmentIndices(cmdBuffer, &renderingInputAttachmentIndexInfo);
        vkd.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipelineLayout, 0u, 1u, &*descriptorSet,
                                  0u, nullptr);
        vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
    }
    vkd.cmdEndRendering(cmdBuffer);

    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        colorImageBarriers[i].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        colorImageBarriers[i].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        colorImageBarriers[i].oldLayout     = VK_IMAGE_LAYOUT_GENERAL;
        colorImageBarriers[i].newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    }
    vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u,
                           0u, NULL, 0u, NULL, colorAttachmentCount, de::dataOrNull(colorImageBarriers));

    const VkImageSubresourceLayers colorSL = makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const VkBufferImageCopy copyRegion     = makeBufferImageCopy({renderSize, renderSize, 1u}, colorSL);
    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
        vkd.cmdCopyImageToBuffer(cmdBuffer, **images[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, **outputBuffers[i], 1u,
                                 &copyRegion);

    endCommandBuffer(vkd, cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, cmdBuffer);
    const tcu::Vec4 threshold(0.005f);

    const std::vector<tcu::Vec4> expectedColors = {
        tcu::Vec4(0.0f, 0.0f, 1.0f, 1.0f), tcu::Vec4(0.0f, 1.0f, 0.0f, 1.0f), tcu::Vec4(0.0f, 1.0f, 1.0f, 1.0f),
        tcu::Vec4(1.0f, 0.0f, 0.0f, 1.0f), tcu::Vec4(1.0f, 0.0f, 1.0f, 1.0f), tcu::Vec4(1.0f, 1.0f, 0.0f, 1.0f),
        tcu::Vec4(1.0f, 1.0f, 1.0f, 1.0f), tcu::Vec4(0.5f, 0.5f, 0.5f, 1.0f),
    };

    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        auto &allocation = outputBuffers[i]->getAllocation();
        invalidateAlloc(vkd, device, allocation);

        tcu::TextureLevel textureLevel(textureFormat, renderSize, renderSize, 1u);
        const tcu::PixelBufferAccess expectedImage = textureLevel.getAccess();
        uint32_t j = i < m_params.inputAttachmentCount ? inputAttachmentImageIndices[i] : i;
        tcu::clear(expectedImage, expectedColors[j]);

        tcu::ConstPixelBufferAccess resultImage(textureFormat, renderSize, renderSize, 1u, allocation.getHostPtr());
        const std::string imageSetDesc = "Image comparison " + de::toString(i);

        if (!tcu::floatThresholdCompare(m_context.getTestContext().getLog(), "Image comparison", imageSetDesc.c_str(),
                                        expectedImage, resultImage, threshold, tcu::COMPARE_LOG_ON_ERROR))
        {
            std::ostringstream msg;
            msg << "vkCmdSetRenderingInputAttachmentIndices set pColorAttachmentInputIndices to: ";
            for (uint32_t attachmentIndex = 0u; attachmentIndex < colorAttachmentCount; ++attachmentIndex)
                msg << (attachmentIndex == 0u ? "" : ", ") << inputAttachmentIndices[attachmentIndex];
            msg << "\nVkRenderingInputAttachmentIndexInfo::pColorAttachmentInputIndices were set to: ";
            for (uint32_t attachmentIndex = 0u; attachmentIndex < m_params.pipelineMappingCount; ++attachmentIndex)
                msg << (attachmentIndex == 0u ? "" : ", ") << inputAttachmentIndicesPipeline[attachmentIndex];

            log << tcu::TestLog::Message << msg.str() << tcu::TestLog::EndMessage;

            return tcu::TestStatus::fail("Fail");
        }
    }

    return tcu::TestStatus::pass("Pass");
}

class AttachmentMappingTestCase : public TestCase
{
public:
    AttachmentMappingTestCase(tcu::TestContext &ctx, const std::string &name, const AttachmentMappingParams &params)
        : TestCase(ctx, name)
        , m_params(params)
    {
    }
    virtual ~AttachmentMappingTestCase(void) = default;
    virtual void checkSupport(Context &context) const;
    virtual void initPrograms(SourceCollections &programCollection) const;
    virtual TestInstance *createInstance(Context &context) const
    {
        return new AttachmentMappingTestInstance(context, m_params);
    }

private:
    const AttachmentMappingParams m_params;
};

void AttachmentMappingTestCase::checkSupport(Context &context) const
{
    context.requireDeviceFunctionality("VK_KHR_dynamic_rendering_local_read");

    const auto &limits = context.getDeviceProperties().limits;

    if (m_params.attachmentCount > limits.maxColorAttachments)
        TCU_THROW(NotSupportedError, "attachmentCount is greater than maxColorAttachments");

    if (m_params.inputAttachmentCount > limits.maxPerStageDescriptorInputAttachments)
        TCU_THROW(NotSupportedError, "inputAttachmentCount is greater than maxPerStageDescriptorInputAttachments");
}

void AttachmentMappingTestCase::initPrograms(SourceCollections &programCollection) const
{
    // vertex shader generates fullscreen quad
    std::string vertSrc("#version 450\n"
                        "void main (void)\n"
                        "{\n"
                        "  const float x = (-1.0+2.0*((gl_VertexIndex & 2)>>1));\n"
                        "  const float y = ( 1.0-2.0* (gl_VertexIndex % 2));\n"
                        "  gl_Position = vec4(x, y, 0.0, 1.0);\n"
                        "}\n");
    programCollection.glslSources.add("vert") << glu::VertexSource(vertSrc);

    const std::vector<tcu::Vec4> expectedColors = {
        tcu::Vec4(0.0f, 0.0f, 1.0f, 1.0f), tcu::Vec4(0.0f, 1.0f, 0.0f, 1.0f), tcu::Vec4(0.0f, 1.0f, 1.0f, 1.0f),
        tcu::Vec4(1.0f, 0.0f, 0.0f, 1.0f), tcu::Vec4(1.0f, 0.0f, 1.0f, 1.0f), tcu::Vec4(1.0f, 1.0f, 0.0f, 1.0f),
        tcu::Vec4(1.0f, 1.0f, 1.0f, 1.0f), tcu::Vec4(0.5f, 0.5f, 0.5f, 1.0f),
    };

    std::stringstream frag0Src;
    frag0Src << "#version 450\n";
    for (uint32_t i = 0; i < m_params.attachmentCount; i++)
        frag0Src << "layout(location = " << i << ") out vec4 outColor" << i << ";\n";
    frag0Src << "void main (void)\n"
                "{\n";
    for (uint32_t i = 0; i < m_params.attachmentCount; i++)
    {
        float r = expectedColors[i].x();
        float g = expectedColors[i].y();
        float b = expectedColors[i].z();
        float a = expectedColors[i].w();
        frag0Src << "  outColor" << i << " = vec4(" << r << ", " << g << ", " << b << ", " << a << ");\n";
    }
    frag0Src << "}\n";
    programCollection.glslSources.add("frag0") << glu::FragmentSource(frag0Src.str());

    if (m_params.inputAttachmentCount > 0)
    {
        std::stringstream frag1Src;
        frag1Src << "#version 450\n";
        for (uint32_t i = 0; i < m_params.inputAttachmentCount; i++)
            frag1Src << "layout(input_attachment_index=" << i << ", binding=" << i << ") uniform subpassInput inColor"
                     << i << ";\n";
        for (uint32_t i = 0; i < m_params.attachmentCount; i++)
            frag1Src << "layout(location = " << i << ") out vec4 outColor" << i << ";\n";
        frag1Src << "void main (void)\n"
                    "{\n";
        for (uint32_t i = 0; i < m_params.attachmentCount; i++)
        {
            if (i < m_params.inputAttachmentCount)
            {
                frag1Src << "  outColor" << i << " = subpassLoad(inColor" << i << ");\n";
            }
            else
            {
                float r = expectedColors[i].x();
                float g = expectedColors[i].y();
                float b = expectedColors[i].z();
                float a = expectedColors[i].w();
                frag1Src << "  outColor" << i << " = vec4(" << r << ", " << g << ", " << b << ", " << a << ");\n";
            }
        }
        frag1Src << "}\n";
        programCollection.glslSources.add("frag1") << glu::FragmentSource(frag1Src.str());
    }
}

enum IOType
{
    None,
    ReadOnly,
    WriteOnly,
    WriteThenRead
};

template <class T, class P = T (*)[1], class R = decltype(std::begin(*std::declval<P>()))>
auto makeStdBeginEnd(void *p, uint32_t n) -> std::pair<R, R>
{
    auto tmp   = std::begin(*P(p));
    auto begin = tmp;
    std::advance(tmp, n);
    return {begin, tmp};
}

// #define PRETTY_PRINTING

static uint32_t calcPossibleTestAttachments(uint32_t maxColorAttachments, uint32_t maxOutputAttachments,
                                            uint32_t maxInputAttachments)
{
    return std::min(std::min(maxColorAttachments, std::min(maxOutputAttachments, maxInputAttachments)), 16u);
}

struct RemappingWithGapTestInstance : public vkt::TestInstance
{
    RemappingWithGapTestInstance(Context &context, uint32_t renderSize, uint32_t maxColorAttachments,
                                 uint32_t maxOutputAttachments, uint32_t maxInputAttachments, IOType ioType)
        : vkt::TestInstance(context)
        , fullAttachmentCount(
              calcPossibleTestAttachments(maxColorAttachments, maxOutputAttachments, maxInputAttachments))
        , gapAttachmentIndex(chooseGapAttachmentIndex(fullAttachmentCount, ioType))
        , m_renderSize(renderSize)
        , m_ioType(ioType)
    {
        DE_ASSERT(m_ioType != IOType::None);
    }

    const uint32_t fullAttachmentCount;
    const uint32_t gapAttachmentIndex;
    std::vector<uint32_t> buildRemapMap(const std::vector<uint32_t> *source) const;
    static uint32_t chooseGapAttachmentIndex(uint32_t attachmentCount, IOType ioType);

protected:
    virtual tcu::TestStatus iterate() override;
    bool verifyResults(const std::vector<de::MovePtr<ImageWithBuffer>> &images, VkFormat format,
                       const std::vector<VkClearValue> &clearValues,
                       const std::vector<de::MovePtr<BufferWithMemory>> &buffers,
                       const std::vector<uint32_t> &writeAttachmentLocationsMap,
                       const std::vector<uint32_t> &readInputAttachmentIndicesMap, std::string &errorMessage);

private:
    const uint32_t m_renderSize;
    const IOType m_ioType;
};

std::vector<uint32_t> RemappingWithGapTestInstance::buildRemapMap(const std::vector<uint32_t> *source) const
{
    auto fillMap = [this](std::vector<uint32_t> &map, uint32_t elemCount, bool preinitialized)
    {
        std::vector<uint32_t> validElements;
        validElements.reserve(elemCount);

        if (false == preinitialized)
        {
            for (uint32_t i = 0u; i < elemCount; ++i)
            {
                if (i != gapAttachmentIndex)
                    validElements.push_back(i);
            }
        }
        else
        {
            for (uint32_t val : map)
            {
                if (val != VK_ATTACHMENT_UNUSED)
                    validElements.push_back(val);
            }
        }

        // Lottery (deterministic shuffle via cyclic shift).
        // Most efficient and reliable for small validSize
        // without external RNG.
        const auto validSize = validElements.size();
        for (uint32_t i = 0u; i < validSize; ++i)
        {
            const uint32_t k              = validElements[i];
            validElements[i]              = validElements[validSize - 1u];
            validElements[validSize - 1u] = k;
        }

        uint32_t validIdx = 0u;
        for (uint32_t i = 0u; i < elemCount; ++i)
        {
            if (i == gapAttachmentIndex)
            {
                map[i] = VK_ATTACHMENT_UNUSED;
            }
            else
            {
                map[i] = validElements[validIdx++];
            }
        }
    };

    if (source == nullptr)
    {
        std::vector<uint32_t> map(fullAttachmentCount);
        fillMap(map, fullAttachmentCount, false);
        return map;
    }

    std::vector<uint32_t> map = *source;
    fillMap(map, uint32_t(map.size()), true);

    return map;
}

uint32_t RemappingWithGapTestInstance::chooseGapAttachmentIndex(uint32_t attachmentCount, IOType ioType)
{
    DE_ASSERT(attachmentCount >= 4u);

    switch (ioType)
    {
    case IOType::ReadOnly:
        return (attachmentCount / 2u) - 1u;
    case IOType::WriteOnly:
        return (attachmentCount / 2u) + 1u;
    case IOType::WriteThenRead:
        return (attachmentCount / 2u);
    default:
        DE_ASSERT(false);
    }

    return 0;
}

tcu::TestStatus RemappingWithGapTestInstance::iterate()
{
    const DeviceInterface &di       = m_context.getDeviceInterface();
    const VkDevice device           = m_context.getDevice();
    Allocator &allocator            = m_context.getDefaultAllocator();
    VkQueue queue                   = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();

    const VkFormat colorFormat          = VK_FORMAT_R32_UINT;
    const VkBufferUsageFlags inputUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    const VkImageUsageFlags colorUsage  = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT |
                                         VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    std::vector<VkFormat> renderingFormats(fullAttachmentCount, VK_FORMAT_UNDEFINED);
    std::vector<de::MovePtr<ImageWithBuffer>> colorAttachments(fullAttachmentCount);
    std::vector<de::MovePtr<BufferWithMemory>> inputAttachments(fullAttachmentCount);
    const VkBufferImageCopy copyRegion{0u, // bufferOffset
                                       0u, // bufferRowLength
                                       0u, // bufferImageHeight
                                       makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u),
                                       makeOffset3D(0, 0, 0),
                                       makeExtent3D(m_renderSize, m_renderSize, 1u)};
    std::vector<VkClearValue> clearValues(fullAttachmentCount);
    std::vector<VkRenderingAttachmentInfo> renderingAttachments(fullAttachmentCount,
                                                                VkRenderingAttachmentInfo(initVulkanStructure()));
    const std::vector<uint32_t> writeAttachmentLocationMap    = buildRemapMap(nullptr);
    const std::vector<uint32_t> readInputAttachmentIndicesMap = buildRemapMap(&writeAttachmentLocationMap);

    const VkImageLayout renderingLayout = VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ;

    for (uint32_t i = 0u; i < fullAttachmentCount; ++i)
    {
        de::MovePtr<ImageWithBuffer> colorAttachment(new ImageWithBuffer(di, device, allocator,
                                                                         makeExtent3D(m_renderSize, m_renderSize, 1u),
                                                                         colorFormat, colorUsage, VK_IMAGE_TYPE_2D));

        const VkBufferCreateInfo inputInfo =
            makeBufferCreateInfo((m_renderSize * m_renderSize * sizeof(uint32_t)), inputUsage);
        de::MovePtr<BufferWithMemory> inputAttachment(new BufferWithMemory(
            di, device, allocator, inputInfo, (MemoryRequirement::HostVisible | MemoryRequirement::Coherent)));

        clearValues[i] = makeClearValueColorU32(i + 1u, i + 2u, i + 3u, i + 4u);

        VkRenderingAttachmentInfo &raInfo = renderingAttachments[i];
        if (gapAttachmentIndex == i)
        {
            renderingAttachments[i].imageView   = VK_NULL_HANDLE;
            renderingAttachments[i].imageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            renderingAttachments[i].loadOp      = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            renderingAttachments[i].storeOp     = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        }
        else
        {
            raInfo.imageView          = colorAttachment->getImageView();
            raInfo.imageLayout        = renderingLayout;
            raInfo.resolveMode        = VK_RESOLVE_MODE_NONE;
            raInfo.resolveImageView   = VK_NULL_HANDLE;
            raInfo.resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            raInfo.loadOp             = VK_ATTACHMENT_LOAD_OP_CLEAR;
            raInfo.storeOp            = VK_ATTACHMENT_STORE_OP_STORE;
            raInfo.clearValue         = clearValues[i];
        }

        {
            auto range = makeStdBeginEnd<uint32_t>(inputAttachment->getAllocation().getHostPtr(),
                                                   uint32_t(m_renderSize * m_renderSize));
            std::fill(range.first, range.second, clearValues[i].color.uint32[0]);
        }

        inputAttachments[i] = inputAttachment;
        colorAttachments[i] = colorAttachment;
        renderingFormats[i] = gapAttachmentIndex == i ? VK_FORMAT_UNDEFINED : colorFormat;
    }

    const bool gapEnabled = gapAttachmentIndex < fullAttachmentCount;
    DescriptorPoolBuilder dsPoolBuilder;
    Move<VkDescriptorPool> descriptorPool =
        dsPoolBuilder.addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, fullAttachmentCount)
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, fullAttachmentCount)
            .build(di, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);

    DescriptorSetLayoutBuilder dsLayoutBuilder;
    for (uint32_t i = 0u; i < fullAttachmentCount; ++i)
    {
        dsLayoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT);
    }
    for (uint32_t i = 0u; i < fullAttachmentCount; ++i)
    {
        dsLayoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT);
    }

    Move<VkDescriptorSetLayout> descriptorSetLayout = dsLayoutBuilder.build(di, device);
    Move<VkDescriptorSet> descriptorSet = makeDescriptorSet(di, device, *descriptorPool, *descriptorSetLayout);
    const VkDescriptorSet descriptorSets[1]{*descriptorSet};

    std::vector<uint32_t> bindingsMap(fullAttachmentCount);
    std::iota(bindingsMap.begin(), bindingsMap.end(), 0u);
    for (uint32_t i = 0u; i < fullAttachmentCount; ++i)
    {
        if (gapAttachmentIndex != i)
            bindingsMap[i] = readInputAttachmentIndicesMap[i];
    }

    std::vector<VkDescriptorBufferInfo> inputInfos(fullAttachmentCount, VkDescriptorBufferInfo{});
    std::vector<VkDescriptorImageInfo> colorInfos(fullAttachmentCount, VkDescriptorImageInfo{});
    std::vector<VkWriteDescriptorSet> descriptorWrites(fullAttachmentCount * 2u,
                                                       VkWriteDescriptorSet(initVulkanStructure()));
    auto makeWriteDescriptorSet = [&](VkDescriptorType type, uint32_t binding, bool imageORbuffer,
                                      uint32_t index) -> VkWriteDescriptorSet
    {
        VkWriteDescriptorSet wds = initVulkanStructure();
        wds.dstSet               = *descriptorSet;
        wds.dstBinding           = binding;
        wds.dstArrayElement      = 0u;
        wds.descriptorCount      = 1u;
        wds.descriptorType       = type;
        wds.pImageInfo           = imageORbuffer ? &colorInfos[index] : nullptr;
        wds.pBufferInfo          = imageORbuffer ? nullptr : &inputInfos[index];

        return wds;
    };

    for (uint32_t i = 0u; i < fullAttachmentCount; ++i)
    {
        if (gapAttachmentIndex == i)
        {
            DE_ASSERT(bindingsMap[i] == i);
        }

        colorInfos[i] = makeDescriptorImageInfo(VK_NULL_HANDLE, colorAttachments[i]->getImageView(), renderingLayout);
        inputInfos[i] = makeDescriptorBufferInfo(inputAttachments[i]->get(), 0u, colorAttachments[i]->getBufferSize());

        const VkWriteDescriptorSet wdsColor =
            makeWriteDescriptorSet(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, bindingsMap[i], true, i);
        const VkWriteDescriptorSet wdsInput =
            makeWriteDescriptorSet(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, (fullAttachmentCount + i), false, i);

        descriptorWrites[i]                         = wdsColor;
        descriptorWrites[(fullAttachmentCount + i)] = wdsInput;
    }

    di.updateDescriptorSets(device, uint32_t(descriptorWrites.size()), descriptorWrites.data(), 0u, nullptr);

    Move<VkShaderModule> vertShaderModule =
        createShaderModule(di, device, m_context.getBinaryCollection().get("gapvert"));
    Move<VkShaderModule> writeFragShaderModule =
        createShaderModule(di, device, m_context.getBinaryCollection().get("wFrag"));
    Move<VkShaderModule> writeReadFragShaderModule =
        createShaderModule(di, device, m_context.getBinaryCollection().get("wrFrag"));

    VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    const VkPipelineColorBlendAttachmentState colorBlendAttachmentState{VK_FALSE,
                                                                        VK_BLEND_FACTOR_ZERO,
                                                                        VK_BLEND_FACTOR_ZERO,
                                                                        VK_BLEND_OP_ADD,
                                                                        VK_BLEND_FACTOR_ZERO,
                                                                        VK_BLEND_FACTOR_ZERO,
                                                                        VK_BLEND_OP_ADD,
                                                                        0xf};
    std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachmentStates(fullAttachmentCount,
                                                                                colorBlendAttachmentState);

    const std::vector<VkViewport> viewports{makeViewport(m_renderSize, m_renderSize)};
    const std::vector<VkRect2D> scissors{makeRect2D(m_renderSize, m_renderSize)};

    VkPipelineColorBlendStateCreateInfo colorBlendStateCreateInfo = initVulkanStructure();
    colorBlendStateCreateInfo.attachmentCount                     = (uint32_t)colorBlendAttachmentStates.size();
    colorBlendStateCreateInfo.pAttachments                        = colorBlendAttachmentStates.data();

    VkRenderingAttachmentLocationInfo writeAttachmentLocationInfo = initVulkanStructure();
    writeAttachmentLocationInfo.colorAttachmentCount              = fullAttachmentCount;
    writeAttachmentLocationInfo.pColorAttachmentLocations         = writeAttachmentLocationMap.data();

    VkRenderingInputAttachmentIndexInfo readInputAttachmentIndexInfo = initVulkanStructure();
    readInputAttachmentIndexInfo.colorAttachmentCount                = fullAttachmentCount;
    readInputAttachmentIndexInfo.pColorAttachmentInputIndices        = readInputAttachmentIndicesMap.data();

    std::vector<uint32_t> readAttachmentLocationsMap(fullAttachmentCount);
    std::iota(readAttachmentLocationsMap.begin(), readAttachmentLocationsMap.end(), 0u);
    VkRenderingAttachmentLocationInfo readAttachmentLocationInfo = initVulkanStructure(&readInputAttachmentIndexInfo);
    readAttachmentLocationInfo.colorAttachmentCount              = fullAttachmentCount;
    readAttachmentLocationInfo.pColorAttachmentLocations         = readAttachmentLocationsMap.data();

    const VkPipelineRenderingCreateInfo writePipelineRCI{
        VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR, // sType
        &writeAttachmentLocationInfo,                         // pNext
        0x0u,                                                 // viewMask
        fullAttachmentCount,                                  // colorAttachmentCount
        renderingFormats.data(),                              // pColorAttachmentFormats
        VK_FORMAT_UNDEFINED,                                  // depthAttachmentFormat
        VK_FORMAT_UNDEFINED                                   // stencilAttachmentFormat
    };

    const VkPipelineRenderingCreateInfo readPipelineRCI{
        VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR, // sType
        &readAttachmentLocationInfo,                          // pNext
        0x0u,                                                 // viewMask
        fullAttachmentCount,                                  // colorAttachmentCount
        renderingFormats.data(),                              // pColorAttachmentFormats
        VK_FORMAT_UNDEFINED,                                  // depthAttachmentFormat
        VK_FORMAT_UNDEFINED                                   // stencilAttachmentFormat
    };

    const VkPushConstantRange pushConstantRange = // break this line
        {VK_SHADER_STAGE_FRAGMENT_BIT, 0u, uint32_t(sizeof(uint32_t))};
    Move<VkPipelineLayout> writePipelineLayout = // break this line
        makePipelineLayout(di, device, VK_NULL_HANDLE, &pushConstantRange);
    Move<VkPipelineLayout> readPipelineLayout = // break this line
        makePipelineLayout(di, device, *descriptorSetLayout, &pushConstantRange);

    Move<VkPipeline> writePipeline = makeGraphicsPipeline(
        di, device, *writePipelineLayout, *vertShaderModule, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
        *writeFragShaderModule, VK_NULL_HANDLE, viewports, scissors, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 0u, 0u,
        &vertexInputState, nullptr, nullptr, nullptr, &colorBlendStateCreateInfo, nullptr, &writePipelineRCI);

    Move<VkPipeline> readPipeline = makeGraphicsPipeline(
        di, device, *readPipelineLayout, *vertShaderModule, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
        *writeReadFragShaderModule, VK_NULL_HANDLE, viewports, scissors, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 0u, 0u,
        &vertexInputState, nullptr, nullptr, nullptr, &colorBlendStateCreateInfo, nullptr, &readPipelineRCI);

    VkRenderingInfo renderingInfo      = initVulkanStructure();
    renderingInfo.renderArea           = scissors[0];
    renderingInfo.layerCount           = 1u;
    renderingInfo.colorAttachmentCount = fullAttachmentCount;
    renderingInfo.pColorAttachments    = renderingAttachments.data();

    Move<VkCommandPool> cmdPool =
        createCommandPool(di, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex);
    Move<VkCommandBuffer> cmd = allocateCommandBuffer(di, device, *cmdPool, vk::VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    const VkMemoryBarrier clearBarrier = makeMemoryBarrier(
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    const VkMemoryBarrier writeReadBarrier = makeMemoryBarrier(
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    VkImageLayout attachmentOldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    auto applyBarriers                = [&](VkAccessFlags srcIAccess, VkAccessFlags dstIAccess, VkImageLayout newLayout,
                             VkPipelineStageFlags srcStageMask, VkPipelineStageFlags dstStageMask,
                             bool alsoBuffers = false, VkAccessFlags srcBAccess = VK_ACCESS_NONE,
                             VkAccessFlags dstBAccess = VK_ACCESS_NONE) -> void
    {
        std::vector<VkImageMemoryBarrier> imageBarriers(fullAttachmentCount - (gapEnabled ? 1u : 0u));
        std::vector<VkBufferMemoryBarrier> bufferBarriers(fullAttachmentCount - (gapEnabled ? 1u : 0u));

        for (uint32_t i = 0u, barrier = 0u; i < fullAttachmentCount; ++i)
        {
            if (gapAttachmentIndex == i)
                continue;

            imageBarriers[barrier] = makeImageMemoryBarrier(srcIAccess, dstIAccess, attachmentOldLayout, newLayout,
                                                            colorAttachments[i]->getImage(),
                                                            colorAttachments[i]->getImageSubresourceRange());

            if (alsoBuffers)
            {
                bufferBarriers[barrier] = makeBufferMemoryBarrier(
                    srcBAccess, dstBAccess, colorAttachments[i]->getBuffer(), 0u, colorAttachments[i]->getBufferSize());
            }

            barrier = barrier + 1u;
        }

        const uint32_t bufferBarrierCount                  = alsoBuffers ? uint32_t(bufferBarriers.size()) : 0u;
        const VkBufferMemoryBarrier *appliedBufferBarriers = alsoBuffers ? bufferBarriers.data() : nullptr;

        di.cmdPipelineBarrier(*cmd, srcStageMask, dstStageMask, VK_DEPENDENCY_BY_REGION_BIT, 0u, nullptr,
                              bufferBarrierCount, appliedBufferBarriers, uint32_t(imageBarriers.size()),
                              imageBarriers.data());

        attachmentOldLayout = newLayout;
    };

    beginCommandBuffer(di, *cmd);

    applyBarriers(VK_ACCESS_NONE, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, renderingLayout,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    di.cmdBeginRendering(*cmd, &renderingInfo);

    di.cmdPipelineBarrier(*cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                          VK_DEPENDENCY_BY_REGION_BIT, 1u, &clearBarrier, 0u, nullptr, 0u, nullptr);

    if (m_ioType == IOType::WriteOnly || m_ioType == IOType::WriteThenRead)
    {
        di.cmdBindPipeline(*cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, *writePipeline);
        di.cmdPushConstants(*cmd, *writePipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0u, pushConstantRange.size,
                            &m_renderSize);
        di.cmdSetRenderingAttachmentLocations(*cmd, &writeAttachmentLocationInfo);
        di.cmdDraw(*cmd, 4u, 1u, 0u, 0u);
    }

    di.cmdPipelineBarrier(*cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                          VK_DEPENDENCY_BY_REGION_BIT, 1u, &writeReadBarrier, 0u, nullptr, 0u, nullptr);

    if (m_ioType == IOType::ReadOnly || m_ioType == IOType::WriteThenRead)
    {
        di.cmdBindPipeline(*cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, *readPipeline);
        di.cmdSetRenderingAttachmentLocations(*cmd, &readAttachmentLocationInfo);
        di.cmdSetRenderingInputAttachmentIndices(*cmd, &readInputAttachmentIndexInfo);
        di.cmdPushConstants(*cmd, *readPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0u, pushConstantRange.size,
                            &m_renderSize);
        di.cmdBindDescriptorSets(*cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, *readPipelineLayout, 0u, 1u, descriptorSets, 0u,
                                 nullptr);
        di.cmdDraw(*cmd, 4u, 1u, 0u, 0u);
    }

    di.cmdEndRendering(*cmd);

    applyBarriers(VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, true, VK_ACCESS_NONE, VK_ACCESS_TRANSFER_WRITE_BIT);
    for (uint32_t i = 0u; i < fullAttachmentCount; ++i)
    {
        if (gapAttachmentIndex == i)
            continue;

        di.cmdCopyImageToBuffer(*cmd, colorAttachments[i]->getImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                colorAttachments[i]->getBuffer(), 1u, &copyRegion);
    }
    applyBarriers(VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_NONE, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                  VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, true, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_NONE);

    endCommandBuffer(di, *cmd);
    submitCommandsAndWait(di, device, queue, *cmd);

    for (uint32_t i = 0u; i < fullAttachmentCount; ++i)
    {
        if (gapAttachmentIndex == i)
            continue;
        invalidateAlloc(di, device, inputAttachments[i]->getAllocation());
    }

    std::string errorMessage;
    if (verifyResults(colorAttachments, colorFormat, clearValues, inputAttachments, writeAttachmentLocationMap,
                      readInputAttachmentIndicesMap, errorMessage))
        return tcu::TestStatus::pass(std::string());

    return tcu::TestStatus::fail(errorMessage);
}

bool RemappingWithGapTestInstance::verifyResults(const std::vector<de::MovePtr<ImageWithBuffer>> &images,
                                                 VkFormat format, const std::vector<VkClearValue> &clearValues,
                                                 const std::vector<de::MovePtr<BufferWithMemory>> &buffers,
                                                 const std::vector<uint32_t> &writeAttachmentLocationsMap,
                                                 const std::vector<uint32_t> &readInputAttachmentIndicesMap,
                                                 std::string &errorMessage)
{
    const double x         = double((fullAttachmentCount * 4 + 1) + // clearColors
                            (m_renderSize * m_renderSize * fullAttachmentCount));
    const uint32_t locStep = uint32_t(std::pow(10.0, std::ceil(std::log10(x))));

#ifdef PRETTY_PRINTING
    std::ostream &output = std::cout;
#else
    auto logMessages = [this](std::ostringstream &messages, std::string &initialMessage)
    {
        std::string line;
        std::istringstream reader(messages.str());
        tcu::TestLog &log = m_context.getTestContext().getLog();
        auto writer       = log << tcu::TestLog::Message;
        writer << initialMessage << '\n';
        while (std::getline(reader, line))
            writer << std::move(line) << '\n';
        writer << tcu::TestLog::EndMessage;
    };
    std::ostringstream logsCollector;
    std::ostream &output = logsCollector;
#endif

    auto printMap = [this](std::ostream &str, const std::string &desc, const std::vector<uint32_t> &m)
    {
        str << desc << " [";
        for (uint32_t i = 0u; i < m.size(); ++i)
        {
            if (i)
                str << ", ";
            if (gapAttachmentIndex == i)
                str << '(';
            str << m[i];
            if (gapAttachmentIndex == i)
                str << ')';
        }
        str << ']' << std::endl;
    };

    auto printAttachment = [&](std::ostream &str, const std::string &resultHeader, uint32_t index, const void *result,
                               const void *expected = nullptr, const std::string &expectedHeader = {},
                               uint32_t indent = 4u)
    {
        const int size = int(m_renderSize);
        std::vector<std::string> lines(m_renderSize + 1u);
        if (expected)
            lines[0] = resultHeader + " (" + std::to_string(index) + ')';
        else
            str << resultHeader << " (" << index << ')' << std::endl;
        uint32_t maxLineLength = uint32_t(resultHeader.length()) + 4u;
        tcu::ConstPixelBufferAccess a(mapVkFormat(format), size, size, 1, result);
        for (int Y = 0; Y < size; ++Y)
        {
            std::ostringstream line;
            for (int X = 0; X < size; ++X)
            {
                const uint32_t c = a.getPixelUint(X, Y).x();
                if (expected)
                    line << c << ' ';
                else
                    str << c << ' ';
            }
            if (expected)
            {
                lines[Y + 1]  = line.str();
                maxLineLength = std::max(maxLineLength, uint32_t(lines[Y].length()));
            }
            else
            {
                str << std::endl;
            }
        }
        if (expected)
        {
            const std::string sIndent = std::string(indent, ' ');
            str << lines[0] << std::string(maxLineLength - uint32_t(lines[0].length()), ' ') << sIndent
                << expectedHeader << " (" << index << ')' << std::endl;
            tcu::ConstPixelBufferAccess b(mapVkFormat(format), size, size, 1, expected);
            for (int Y = 0; Y < size; ++Y)
            {
                str << lines[Y + 1] << std::string(maxLineLength - uint32_t(lines[Y + 1].length()), ' ') << sIndent;
                for (int X = 0; X < size; ++X)
                {
                    const uint32_t c = b.getPixelUint(X, Y).x();
                    str << c << ' ';
                }
                str << std::endl;
            }
        }
    };

    if (m_ioType == IOType::WriteOnly || m_ioType == IOType::WriteThenRead)
    {
        uint32_t writeColorCount     = 0u;
        uint32_t writeColorMismatch  = 0u;
        uint32_t writeMarginCount    = 0u;
        uint32_t writeMarginMismatch = 0u;
        std::vector<std::vector<uint32_t>> expected(fullAttachmentCount);
        for (uint32_t i = 0u; i < fullAttachmentCount; ++i)
        {
            if (gapAttachmentIndex == i)
                continue;

            expected[i].resize(m_renderSize * m_renderSize);

            const uint32_t locData = writeAttachmentLocationsMap[i];

            tcu::ConstPixelBufferAccess a(mapVkFormat(format), int(m_renderSize), int(m_renderSize), 1,
                                          images[i]->getBufferAllocation().getHostPtr());
            for (int Y = 0; Y < int(m_renderSize); ++Y)
            {
                for (int X = 0; X < int(m_renderSize); ++X)
                {
                    const int K = Y * int(m_renderSize) + X;
                    // color[] = k.y * widtk + k.x + ((i + 1) * locStep);
                    const uint32_t referenceColor = K + ((locData + 1u) * locStep);
                    const uint32_t clearColor     = clearValues[i].color.uint32[0];
                    const uint32_t resultColor    = a.getPixelUint(X, Y).x();
                    if (X >= int(m_renderSize / 4) && X < int((m_renderSize * 3) / 4) && Y >= int(m_renderSize / 4) &&
                        Y < int((m_renderSize * 3) / 4))
                    {
                        expected[i][K] = referenceColor;

                        ++writeColorCount;
                        if (resultColor != referenceColor)
                            ++writeColorMismatch;
                    }
                    else
                    {
                        expected[i][K] = clearColor;

                        ++writeMarginCount;
                        if (resultColor != clearColor)
                            ++writeMarginMismatch;
                    }
                }
            }
        }

        if (0u != writeColorMismatch || 0u != writeMarginMismatch)
        {
            printMap(output, "Attachment locations map: ", writeAttachmentLocationsMap);

            for (uint32_t i = 0u; i < fullAttachmentCount; ++i)
            {
                if (gapAttachmentIndex == i)
                    continue;

                printAttachment(output, "Input Attachment", i, images[i]->getBufferAllocation().getHostPtr(),
                                expected[i].data(), "Reference");
            }

            std::ostringstream os;
            os << "Phase write - ";
            os << "mismatch margin: " << writeMarginMismatch << '/' << writeMarginCount;
            os << ", mismatch color: " << writeColorMismatch << '/' << writeColorCount;
            os.flush();

            errorMessage = os.str();

#ifndef PRETTY_PRINTING
            logMessages(logsCollector, errorMessage);
#endif
            return false;
        }

        if (m_ioType == IOType::WriteOnly)
        {
            return true;
        }
    }

    // verify outputs from read rendering
    if (m_ioType == IOType::ReadOnly || m_ioType == IOType::WriteThenRead)
    {
        uint32_t readColorCount     = 0u;
        uint32_t readColorMismatch  = 0u;
        uint32_t readMarginCount    = 0u;
        uint32_t readMarginMismatch = 0u;
        std::vector<std::vector<uint32_t>> expected(fullAttachmentCount);
        for (uint32_t i = 0u; i < fullAttachmentCount; ++i)
        {
            if (gapAttachmentIndex == i)
                continue;

            expected[i].resize(m_renderSize * m_renderSize);

            const uint32_t inputIndex = [&]
            {
                auto it = std::find(readInputAttachmentIndicesMap.begin(), readInputAttachmentIndicesMap.end(), i);
                DE_ASSERT(readInputAttachmentIndicesMap.end() != it);
                return static_cast<uint32_t>(it - readInputAttachmentIndicesMap.begin());
            }();

            const uint32_t *bufferData =
                reinterpret_cast<uint32_t const *>(buffers[i].get()->getAllocation().getHostPtr());
            const uint32_t expectedMargin = clearValues[i].color.uint32[0];

            for (uint32_t Y = 0; Y < m_renderSize; ++Y)
            {
                for (uint32_t X = 0; X < m_renderSize; ++X)
                {
                    const uint32_t K = Y * m_renderSize + X;
                    // writePipeline: color[i] = k.y * widtk + k.x + ((i + 1) * locStep);
                    // !writePipeline: clearColor
                    const uint32_t expectedInput = (m_ioType == IOType::ReadOnly) ?
                                                       clearValues[inputIndex].color.uint32[0] :
                                                       (K + ((writeAttachmentLocationsMap[inputIndex] + 1u) * locStep));
                    // outColor[i] = subpassLoad(i).x + ((i + 1) * locStep) * 10);
                    const uint32_t expectedColor = expectedInput + ((i + 1u) * locStep * 10u);

                    const uint32_t resultColor = bufferData[K];

                    if (X >= (m_renderSize / 4) && X < ((m_renderSize * 3) / 4) && Y >= (m_renderSize / 4) &&
                        Y < ((m_renderSize * 3) / 4))
                    {
                        expected[i][K] = expectedColor;

                        ++readColorCount;
                        if (resultColor != expectedColor)
                            ++readColorMismatch;
                    }
                    else
                    {
                        expected[i][K] = expectedMargin;

                        ++readMarginCount;
                        if (resultColor != expectedMargin)
                            ++readMarginMismatch;
                    }
                }
            }
        }

        if (0u != readColorMismatch || 0u != readMarginMismatch)
        {
            printMap(output, "Input attachment indices map: ", readInputAttachmentIndicesMap);

            for (uint32_t i = 0u; i < fullAttachmentCount; ++i)
            {
                if (gapAttachmentIndex == i)
                    continue;

                printAttachment(output, "Color Attachment", i, buffers[i].get()->getAllocation().getHostPtr(),
                                expected[i].data(), "Reference");
            }

            std::ostringstream os;
            os << "Phase read - ";
            os << "mismatch margin: " << readMarginMismatch << '/' << readMarginCount;
            os << ", mismatch color: " << readColorMismatch << '/' << readColorCount;
            os.flush();

            errorMessage = os.str();

#ifndef PRETTY_PRINTING
            logMessages(logsCollector, errorMessage);
#endif
            return false;
        }

        return true;
    }

    DE_ASSERT(false);
    return false;
}

class RemappingWithGapTestCase : public LocalReadTestCase
{
    void checkSupport(Context &context) const override
    {
        LocalReadTestCase::checkSupport(context);
        if (VK_FALSE == context.getDeviceFeatures().fragmentStoresAndAtomics)
            TCU_THROW(NotSupportedError, "fragmentStoresAndAtomics not supported");
    }
    TestInstance *createInstance(Context &context) const override
    {
        return new RemappingWithGapTestInstance(context, m_renderSize, m_maxColorAttachments, m_maxOutputAttachments,
                                                m_maxInputAttachments, getInstanceIOType());
    }
    IOType getInstanceIOType() const;
    void initPrograms(SourceCollections &programCollection) const override;
    void delayedInit() override;

    uint32_t m_renderSize;
    uint32_t m_maxColorAttachments  = 4u; // minimum guaranteed by the spec
    uint32_t m_maxInputAttachments  = 4u; // minimum guaranteed by the spec
    uint32_t m_maxOutputAttachments = 4u; // minimum guaranteed by the spec

public:
    RemappingWithGapTestCase(tcu::TestContext &context, const std::string &name, TestType testType,
                             SharedGroupParams sgp)
        : LocalReadTestCase(context, name, testType, sgp)
        , m_renderSize(sgp->renderSize)
    {
    }
};

void RemappingWithGapTestCase::initPrograms(SourceCollections &programCollection) const
{
    const std::string vertexSource(R"glsl(
    #version 450
    void main() {
    vec2 offset = vec2(
        (gl_VertexIndex & 1) == 0 ? -1.0 : 1.0,
        (gl_VertexIndex & 2) == 0 ? -1.0 : 1.0);
    gl_Position = vec4(offset * 0.5, 0.0, 1.0);
    })glsl");
    programCollection.glslSources.add("gapvert") << glu::VertexSource(vertexSource);

    const uint32_t fullAttachmentCount =
        calcPossibleTestAttachments(m_maxColorAttachments, m_maxOutputAttachments, m_maxInputAttachments);
    const uint32_t gapAttachmentIndex =
        RemappingWithGapTestInstance::chooseGapAttachmentIndex(fullAttachmentCount, getInstanceIOType());
    std::ostringstream writeFragmentSource;
    std::ostringstream readFragmentSource;
    writeFragmentSource << "#version 450\n";
    readFragmentSource << "#version 450\n";
    for (uint32_t i = 0u; i < fullAttachmentCount; ++i)
    {
        if (gapAttachmentIndex == i)
            continue;

        writeFragmentSource << "layout(location = " << i << ") out uint color" << i << ";\n";

        readFragmentSource << "layout(binding = " << i << ", input_attachment_index = " << i
                           << ") "
                              "uniform usubpassInput inColor"
                           << i << ";\n";
        readFragmentSource << "layout(binding = " << (fullAttachmentCount + i)
                           << ") "
                              "buffer OutColor"
                           << i << " { uint outColor" << i << "[]; };\n";
    }
    writeFragmentSource << "layout(push_constant) uniform PC { uint width; };\n";
    readFragmentSource << "layout(push_constant) uniform PC { uint width; };\n";
    writeFragmentSource << "void main() {\n";
    readFragmentSource << "void main() {\n";
    writeFragmentSource << "  uvec2 k = uvec2(gl_FragCoord);\n";
    const double x         = double((fullAttachmentCount * 4 + 1) + // clearColors
                            (m_renderSize * m_renderSize * fullAttachmentCount));
    const uint32_t locStep = uint32_t(std::pow(10.0, std::ceil(std::log10(x))));
    for (uint32_t i = 0u; i < fullAttachmentCount; ++i)
    {
        if (gapAttachmentIndex == i)
            continue;

        writeFragmentSource << "  color" << i << " = "
                            << "k.y * width + k.x + " << ((i + 1) * locStep) << ";\n";

        readFragmentSource << "   uint color" << i << " = "
                           << "subpassLoad(inColor" << i << ").x + " << ((i + 1) * locStep * 10) << ";\n";
        readFragmentSource << "   outColor" << i << "[uint(gl_FragCoord.y) * width + uint(gl_FragCoord.x)] = color" << i
                           << ";\n";
    }
    writeFragmentSource << "}\n";
    readFragmentSource << "}\n";
    writeFragmentSource.flush();
    readFragmentSource.flush();
    programCollection.glslSources.add("wFrag") << glu::FragmentSource(writeFragmentSource.str());
    programCollection.glslSources.add("wrFrag") << glu::FragmentSource(readFragmentSource.str());
}

void RemappingWithGapTestCase::delayedInit()
{
    if (auto cm = getContextManager(); cm && m_testCtx.getCommandLine().isVendorSpecific())
    {
        const VkPhysicalDeviceLimits limits = cm->getDeviceFeaturesAndProperties().getDeviceProperties().limits;
        m_maxColorAttachments               = limits.maxColorAttachments;
        m_maxOutputAttachments              = limits.maxFragmentOutputAttachments;
        m_maxInputAttachments               = limits.maxPerStageDescriptorInputAttachments;
    }
}
IOType RemappingWithGapTestCase::getInstanceIOType() const
{
    IOType ioType = IOType::None;
    switch (m_testType)
    {
    case TestType::MAX_REMAPPED_ATTACHMENTS_WITH_GAP_READ_ONLY:
        ioType = IOType::ReadOnly;
        break;
    case TestType::MAX_REMAPPED_ATTACHMENTS_WITH_GAP_WRITE_ONLY:
        ioType = IOType::WriteOnly;
        break;
    case TestType::MAX_REMAPPED_ATTACHMENTS_WITH_GAP_WRITE_THEN_READ:
        ioType = IOType::WriteThenRead;
        break;
    default:
        ioType = IOType::None;
    }
    return ioType;
}

} // namespace

tcu::TestCaseGroup *createDynamicRenderingLocalReadTests(tcu::TestContext &testContext,
                                                         const SharedGroupParams grpParams)
{
    return createTestGroup2(
        testContext, "local_read",
        [grpParams](tcu::TestCaseGroup *mainGroup)
        {
            auto &testCtx = mainGroup->getTestContext();

            struct TestConfig
            {
                std::string name;
                TestType testType;
            };
            std::vector<TestConfig> testConfigs{
                {"max_input_attachments", TestType::MAX_INPUT_ATTACHMENTS},
                {"max_attachments_remapped_repeatedly", TestType::MAX_ATTACHMENTS_REMAPPED_REPEATEDLY},
                {"input_attachments_without_mapping", TestType::INPUT_ATTACHMENTS_WITHOUT_MAPPING},
                {"unused_writen_discarded", TestType::UNUSED_WRITEN_DISCARDED},
                {"depth_stencil_mapping_to_no_index", TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX},
                {"depth_stencil_mapping_to_no_index_depth_clear",
                 TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_DEPTH_CLEAR},
                {"depth_stencil_mapping_to_no_index_stencil_clear",
                 TestType::DEPTH_STENCIL_MAPPING_TO_NO_INDEX_STENCIL_CLEAR},
                {"depth_stencil_mapping_to_same_index", TestType::DEPTH_STENCIL_MAPPING_TO_SAME_INDEX},
                {"depth_stencil_mapping_to_large_index", TestType::DEPTH_STENCIL_MAPPING_TO_LARGE_INDEX},
                {"depth_mapping_stencil_not", TestType::DEPTH_MAPPING_STENCIL_NOT},
                {"mapping_not_affecting_blend_state", TestType::MAPPING_NOT_AFFECTING_BLEND_STATE},
                {"interaction_with_color_write_enable", TestType::INTERACTION_WITH_COLOR_WRITE_ENABLE},
                {"interaction_with_graphics_pipeline_library", TestType::INTERACTION_WITH_GRAPHICS_PIPELINE_LIBRARY},
                {"interaction_with_extended_dynamic_state3", TestType::INTERACTION_WITH_EXTENDED_DYNAMIC_STATE3},
                {"interaction_with_shader_object", TestType::INTERACTION_WITH_SHADER_OBJECT},
                {"remap_single_attachment_monolithic", TestType::REMAP_SINGLE_ATTACHMENT_MONOLITHIC},
                {"remap_single_attachment_fast_lib", TestType::REMAP_SINGLE_ATTACHMENT_FAST_LIB},
                {"remap_single_attachment_shader_object", TestType::REMAP_SINGLE_ATTACHMENT_SHADER_OBJECT},
                {"feedback_loop", TestType::FEEDBACK_LOOP},
                {"feedback_loop_with_shader_object", TestType::FEEDBACK_LOOP_ESO},
                {"feedback_loop_msaa", TestType::FEEDBACK_LOOP_MSAA},
                {"frag_shader_only_color", TestType::FRAG_SHADER_ONLY_COLOR},
            };

            for (const auto &testConfig : testConfigs)
            {
                if (grpParams->pipelineConstructionType != PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC &&
                    isConstructionTypeInvariant(testConfig.testType))
                    continue;

                mainGroup->addChild(new LocalReadTestCase(testCtx, testConfig.name, testConfig.testType, grpParams));
            }

            // Test pColorAttachmentLocations set to NULL
            if (!grpParams->useSecondaryCmdBuffer)
            {
                if (!isConstructionTypeShaderObject(grpParams->pipelineConstructionType))
                {
                    for (const auto nullBeforeIdentity : {false, true})
                    {
                        const std::string testName = std::string("null_color_attachment_location_with_locationinfo") +
                                                     (nullBeforeIdentity ? "_before_identity" : "");
                        mainGroup->addChild(new NullAttachmentLocationsTestCase(
                            testCtx, testName, false /* commandMode */, false /* nullAfterRemap */, nullBeforeIdentity,
                            grpParams->pipelineConstructionType));
                    }
                }

                for (const auto nullAfterRemap : {false, true})
                {
                    const std::string testName = std::string("null_color_attachment_location_with_command") +
                                                 (nullAfterRemap ? "_after_remap" : "");
                    mainGroup->addChild(new NullAttachmentLocationsTestCase(
                        testCtx, testName, true /* commandMode */, nullAfterRemap, false /* nullBeforeIdentity */,
                        grpParams->pipelineConstructionType));
                }
            }

            // Test mapping to (unused) locations higher than default locations
            if (!grpParams->useSecondaryCmdBuffer)
            {
                for (const auto numAttachments : {1, 2})
                {
                    for (uint32_t firstRemapLocation = numAttachments; firstRemapLocation <= kMaxLocation;
                         firstRemapLocation++)
                    {
                        const auto lastLocation =
                            firstRemapLocation + (numAttachments - 1u); // includes first used location

                        if (lastLocation > kMaxLocation)
                            break;

                        const struct
                        {
                            RemapClearType clearType;
                            const char *suffix;
                        } clearTypes[] = {
                            {RemapClearType::NONE, ""},
                            {RemapClearType::CLEAR, "_clear"},
                            {RemapClearType::CONDITIONAL_CLEAR, "_conditional_clear"},
                            {RemapClearType::CONDITIONAL_CLEAR_DISCARD, "_conditional_clear_discard"},
                            {RemapClearType::CONDITIONAL_CLEAR_INVERTED, "_conditional_clear_inverted"},
                        };

                        for (const auto &clearType : clearTypes)
                        {
                            const std::string testName = "mapping_" + de::toString(numAttachments) +
                                                         "_attachments_to_locs_from_" +
                                                         de::toString(firstRemapLocation) + clearType.suffix;
                            mainGroup->addChild(new RemappingToHighLocationTestCase(
                                testCtx, testName, numAttachments, firstRemapLocation, clearType.clearType,
                                grpParams->pipelineConstructionType));
                        }
                    }
                }
            }

            // Test mismatched pipeline input attachment mapping with render pass attachment mapping
            if (!grpParams->useSecondaryCmdBuffer)
            {
                struct AttachmentMappingTest
                {
                    uint32_t pipelineMappingCount;
                    uint32_t inputAttachmentCount;
                    uint32_t attachmentCount;
                    bool differentIndices;
                    const char *name;
                } attachmentMappingTests[] = {
                    {0, 0, 4, false, "attachment_mapping_no_mappings"},
                    {2, 0, 4, false, "attachment_mapping_some_mappings"},
                    {4, 0, 4, false, "attachment_mapping_all_mappings"},
                    {2, 0, 4, true, "attachment_mapping_some_mappings_different"},
                    {4, 0, 4, true, "attachment_mapping_all_mappings_different"},
                    {2, 2, 4, false, "attachment_mapping_input_attachments"},
                    {4, 2, 4, false, "attachment_mapping_input_attachments_all"},
                    {3, 2, 4, false, "attachment_mapping_input_attachments_superset"},
                    {4, 2, 4, true, "attachment_mapping_input_attachments_all_different"},
                    {3, 2, 4, true, "attachment_mapping_input_attachments_superset_different"},
                    {4, 4, 8, false, "attachment_mapping_input_attachments_4"},
                    {8, 4, 8, false, "attachment_mapping_input_attachments_all_4"},
                    {6, 4, 8, false, "attachment_mapping_input_attachments_superset_4"},
                    {8, 4, 8, true, "attachment_mapping_input_attachments_all_different_4"},
                    {6, 4, 8, true, "attachment_mapping_input_attachments_superset_different_4"},
                    {6, 6, 8, false, "attachment_mapping_input_attachments_6"},
                    {8, 6, 8, false, "attachment_mapping_input_attachments_all_6"},
                    {7, 6, 8, false, "attachment_mapping_input_attachments_superset_6"},
                    {8, 6, 8, true, "attachment_mapping_input_attachments_all_different_6"},
                    {7, 6, 8, true, "attachment_mapping_input_attachments_superset_different_6"},
                };

                for (const auto &attachmentMappingTest : attachmentMappingTests)
                {
                    AttachmentMappingParams params;
                    params.pipelineMappingCount = attachmentMappingTest.pipelineMappingCount;
                    params.inputAttachmentCount = attachmentMappingTest.inputAttachmentCount;
                    params.attachmentCount      = attachmentMappingTest.attachmentCount;
                    params.differentIndices     = attachmentMappingTest.differentIndices;
                    mainGroup->addChild(new AttachmentMappingTestCase(testCtx, attachmentMappingTest.name, params));
                }
            }

            // Local Read tests with a gap between attachments
            const TestConfig gapTestConfigs[]{
                {"max_remapped_attachments_with_gap_read_only", TestType::MAX_REMAPPED_ATTACHMENTS_WITH_GAP_READ_ONLY},
                {"max_remapped_attachments_with_gap_write_only",
                 TestType::MAX_REMAPPED_ATTACHMENTS_WITH_GAP_WRITE_ONLY},
                {"max_remapped_attachments_with_gap_write_read",
                 TestType::MAX_REMAPPED_ATTACHMENTS_WITH_GAP_WRITE_THEN_READ},
            };
            for (const TestConfig &testConfig : gapTestConfigs)
            {
                if (grpParams->pipelineConstructionType != PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC &&
                    isConstructionTypeInvariant(testConfig.testType))
                    continue;

                mainGroup->addChild(
                    new RemappingWithGapTestCase(testCtx, testConfig.name, testConfig.testType, grpParams));
            }

            // Test pseudorandom sequences with suspend/resume.
            {
                for (const bool resolveDepth : {false, true})
                {
                    const auto maxSeedOffset = 10u;
                    for (uint32_t seedOffset = 0u; seedOffset < maxSeedOffset; ++seedOffset)
                    {
                        const auto testName = std::string("suspend_resume_small_fb") +
                                              (resolveDepth ? "_with_depth_resolve" : "") + "_test" +
                                              std::to_string(seedOffset);
                        SuspendResume::ParamsPtr params(new SuspendResume::Params{
                            grpParams, seedOffset, resolveDepth, false,
                            true, // Small framebuffer.
                        });
                        mainGroup->addChild(new SuspendResume::Case(testCtx, testName, params));
                    }
                }
            }
        });
}

} // namespace vkt::renderpass
