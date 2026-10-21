/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2019 Advanced Micro Devices, Inc.
 * Copyright (c) 2019 The Khronos Group Inc.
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
 * \brief Tests for VK_AMD_shader_fragment_mask
 *//*--------------------------------------------------------------------*/

#include "vktPipelineMultisampleShaderFragmentMaskTests.hpp"
#include "vktPipelineMakeUtil.hpp"
#include "vktTestCase.hpp"
#include "vktCustomInstancesDevices.hpp"
#include "tcuTestHierarchyUtil.hpp"

#include "vkCmdUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkMemUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkTypeUtil.hpp"
#include "vkRefUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkPrograms.hpp"
#include "vkImageUtil.hpp"

#include "deUniquePtr.hpp"
#include "deSharedPtr.hpp"
#include "deRandom.hpp"

#include "tcuVector.hpp"
#include "tcuImageCompare.hpp"
#include "tcuTextureUtil.hpp"

#include <string>
#include <vector>
#include <cstring>

namespace vkt::pipeline
{
namespace
{
using namespace vk;
using de::MovePtr;
using de::SharedPtr;
using tcu::UVec2;
using tcu::UVec4;
using tcu::Vec2;
using tcu::Vec4;

typedef SharedPtr<Unique<VkImageView>> ImageViewSp;

struct PositionColor
{
    tcu::Vec4 position;
    VkClearColorValue color;

    PositionColor(const tcu::Vec4 &pos, const tcu::UVec4 &col) : position(pos)
    {
        std::memcpy(color.uint32, col.getPtr(), sizeof(color.uint32));
    }

    PositionColor(const tcu::Vec4 &pos, const tcu::Vec4 &col) : position(pos)
    {
        std::memcpy(color.float32, col.getPtr(), sizeof(color.float32));
    }

    PositionColor(const PositionColor &rhs) : position(rhs.position), color(rhs.color)
    {
    }
};

//! Make a (unused) sampler.
Move<VkSampler> makeSampler(const DeviceInterface &vk, const VkDevice device)
{
    const VkSamplerCreateInfo samplerParams = {
        VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,   // VkStructureType         sType;
        nullptr,                                 // const void*             pNext;
        (VkSamplerCreateFlags)0,                 // VkSamplerCreateFlags    flags;
        VK_FILTER_NEAREST,                       // VkFilter                magFilter;
        VK_FILTER_NEAREST,                       // VkFilter                minFilter;
        VK_SAMPLER_MIPMAP_MODE_NEAREST,          // VkSamplerMipmapMode     mipmapMode;
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   // VkSamplerAddressMode    addressModeU;
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   // VkSamplerAddressMode    addressModeV;
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   // VkSamplerAddressMode    addressModeW;
        0.0f,                                    // float                   mipLodBias;
        VK_FALSE,                                // VkBool32                anisotropyEnable;
        1.0f,                                    // float                   maxAnisotropy;
        VK_FALSE,                                // VkBool32                compareEnable;
        VK_COMPARE_OP_ALWAYS,                    // VkCompareOp             compareOp;
        0.0f,                                    // float                   minLod;
        0.0f,                                    // float                   maxLod;
        VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, // VkBorderColor           borderColor;
        VK_FALSE,                                // VkBool32                unnormalizedCoordinates;
    };
    return createSampler(vk, device, &samplerParams);
}

Move<VkImage> makeImage(const DeviceInterface &vk, const VkDevice device, const VkFormat format, const UVec2 &size,
                        const uint32_t layers, const VkSampleCountFlagBits samples, const VkImageUsageFlags usage)
{
    const VkImageCreateInfo imageParams = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                             // const void* pNext;
        (VkImageCreateFlags)0,               // VkImageCreateFlags flags;
        VK_IMAGE_TYPE_2D,                    // VkImageType imageType;
        format,                              // VkFormat format;
        makeExtent3D(size.x(), size.y(), 1), // VkExtent3D extent;
        1u,                                  // uint32_t mipLevels;
        layers,                              // uint32_t arrayLayers;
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

std::vector<PositionColor> genShapes(const VkFormat colorFormat)
{
    std::vector<PositionColor> vertices;

    if (colorFormat == VK_FORMAT_R8G8B8A8_UNORM)
    {
        vertices.push_back(PositionColor(Vec4(0.0f, -0.75f, 0.0f, 1.0f), Vec4(0.5f, 0.5f, 0.5f, 1.0f)));
        vertices.push_back(PositionColor(Vec4(-0.75f, 0.75f, 0.0f, 1.0f), Vec4(1.0f, 0.5f, 0.5f, 1.0f)));
        vertices.push_back(PositionColor(Vec4(0.75f, 0.65f, 0.0f, 1.0f), Vec4(0.0f, 0.5f, 1.0f, 1.0f)));
    }
    else
    {
        vertices.push_back(PositionColor(Vec4(0.0f, -0.75f, 0.0f, 1.0f), UVec4(0xabcdu, 0u, 0u, 0u)));
        vertices.push_back(PositionColor(Vec4(-0.75f, 0.75f, 0.0f, 1.0f), UVec4(0xbcdeu, 0u, 0u, 0u)));
        vertices.push_back(PositionColor(Vec4(0.75f, 0.65f, 0.0f, 1.0f), UVec4(0xcdefu, 0u, 0u, 0u)));
    }

    return vertices;
}

//! Map color image format to a convenient format used in vertex attributes
VkFormat getVertexInputColorFormat(const VkFormat colorImageFormat)
{
    switch (tcu::getTextureChannelClass(mapVkFormat(colorImageFormat).type))
    {
    case tcu::TEXTURECHANNELCLASS_FLOATING_POINT:
    case tcu::TEXTURECHANNELCLASS_SIGNED_FIXED_POINT:
    case tcu::TEXTURECHANNELCLASS_UNSIGNED_FIXED_POINT:
        return VK_FORMAT_R32G32B32A32_SFLOAT;

    case tcu::TEXTURECHANNELCLASS_SIGNED_INTEGER:
        return VK_FORMAT_R32G32B32A32_SINT;

    case tcu::TEXTURECHANNELCLASS_UNSIGNED_INTEGER:
        return VK_FORMAT_R32G32B32A32_UINT;

    default:
        DE_ASSERT(0);
        return VK_FORMAT_UNDEFINED;
    }
}

enum SampleSource
{
    SAMPLE_SOURCE_IMAGE,         //!< texel fetch from an image
    SAMPLE_SOURCE_SUBPASS_INPUT, //!< texel fetch from an input attachment
};

// Device for use in fragment mask tests, which require the VK_AMD_shader_fragment extension.
// Shared by all test cases of the group; owned by ShaderFragmentMaskTestGroup.
struct SharedFragmentMaskDevice : tcu::SharedResourceBase
{
    InstanceWrapper instance;
    DeviceWrapper device;

    void setup(Context &context)
    {
        // setup shared data only once
        if (*device)
            return;

        instance = InstanceWrapper(context);

        const float queuePriority              = 1.0;
        const VkDeviceQueueCreateInfo queues[] = {{
            VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, (VkDeviceQueueCreateFlags)0,
            context.getUniversalQueueFamilyIndex(),
            1u,             // queueCount
            &queuePriority, // pQueuePriorities
        }};

        const auto &vki                              = instance.getDriver();
        const auto physicalDevice                    = instance.getPhysicalDevice();
        std::vector<const char *> creationExtensions = context.getDeviceCreationExtensions();

        VkPhysicalDeviceFeatures2 features2                                                = initVulkanStructure();
        VkPhysicalDeviceDescriptorBufferFeaturesEXT descriptorBufferFeatures               = initVulkanStructure();
        VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT graphicsPipelineLibraryFeatures = initVulkanStructure();
        VkPhysicalDeviceDynamicRenderingFeaturesKHR dynamicRenderingFeatures               = initVulkanStructure();
        VkPhysicalDeviceShaderObjectFeaturesEXT shaderObjectFeatures = initVulkanStructure(&dynamicRenderingFeatures);

        const auto addFeatures = makeStructChainAdder(&features2);

        if (context.isDeviceFunctionalitySupported("VK_EXT_descriptor_buffer"))
            addFeatures(&descriptorBufferFeatures);

        if (context.isDeviceFunctionalitySupported("VK_EXT_graphics_pipeline_library"))
            addFeatures(&graphicsPipelineLibraryFeatures);

        if (context.isDeviceFunctionalitySupported("VK_EXT_shader_object"))
            addFeatures(&shaderObjectFeatures);

        vki.getPhysicalDeviceFeatures2(physicalDevice, &features2);
        descriptorBufferFeatures.descriptorBuffer = VK_FALSE;
        features2.features.robustBufferAccess     = VK_FALSE; // Disable robustness features.
        creationExtensions.push_back("VK_AMD_shader_fragment_mask");

        VkDeviceCreateInfo createInfo      = initVulkanStructure(&features2);
        createInfo.flags                   = 0u;
        createInfo.queueCreateInfoCount    = (uint32_t)de::arrayLength(queues);
        createInfo.pQueueCreateInfos       = queues;
        createInfo.enabledLayerCount       = 0u;
        createInfo.ppEnabledLayerNames     = nullptr;
        createInfo.enabledExtensionCount   = de::sizeU32(creationExtensions);
        createInfo.ppEnabledExtensionNames = de::dataOrNull(creationExtensions);
        createInfo.pEnabledFeatures        = nullptr;

        device = instance.createCustomDevice(physicalDevice, &createInfo);
    }

    VkQueue getUniversalQueue(Context &context) const
    {
        return getDeviceQueue(device.getDriver(), *device, context.getUniversalQueueFamilyIndex(), 0);
    }

    void reset() override
    {
        // device must be destroyed before the instance
        device   = {};
        instance = {};
    }
};

//! The parameters that define a test case
struct TestParams
{
    PipelineConstructionType pipelineConstructionType;
    UVec2 renderSize;
    uint32_t numLayers;        //!< 1 or N for layered image
    SampleSource sampleSource; //!< source of texel fetch
    VkSampleCountFlagBits numColorSamples;
    VkFormat colorFormat; //!< Color attachment format

    TestParams(void) : numLayers(), sampleSource(SAMPLE_SOURCE_IMAGE), numColorSamples(), colorFormat()
    {
    }
};

//! Common data used by the test
struct WorkingData
{
    uint32_t numVertices; //!< Number of vertices defined in the vertex buffer
    Move<VkBuffer> vertexBuffer;
    MovePtr<Allocation> vertexBufferAlloc;
    Move<VkImage> colorImage; //!< Color image
    MovePtr<Allocation> colorImageAlloc;
    Move<VkImageView> colorImageView; //!< Color image view spanning all layers
    Move<VkBuffer> colorBuffer;       //!< Buffer used to copy image data
    MovePtr<Allocation> colorBufferAlloc;
    VkDeviceSize colorBufferSize;
    Move<VkSampler> defaultSampler; //!< Unused sampler, we are using texel fetches

    WorkingData(void) : numVertices(), colorBufferSize()
    {
    }
};

std::vector<VkClearValue> genClearValues(const VkFormat format, const uint32_t count)
{
    std::vector<VkClearValue> clearValues;
    de::Random rng(332);

    switch (format)
    {
    case VK_FORMAT_R8G8B8A8_UNORM:
        for (uint32_t i = 0u; i < count; ++i)
            clearValues.push_back(makeClearValueColorF32(rng.getFloat(), rng.getFloat(), rng.getFloat(), 1.0f));
        break;

    case VK_FORMAT_R32_UINT:
    case VK_FORMAT_R32_SINT:
        for (uint32_t i = 0u; i < count; ++i)
            clearValues.push_back(makeClearValueColorU32(rng.getUint32(), 0u, 0u, 0u));
        break;

    default:
        DE_FATAL("Clear color not defined for this format");
        break;
    }

    return clearValues;
}

class FragmentMaskTestInstance : public TestInstance
{
public:
    FragmentMaskTestInstance(Context &context, const TestParams &params, SharedFragmentMaskDevice &sharedData)
        : TestInstance(context)
        , m_params(params)
        , m_sharedData(sharedData)
    {
    }

    tcu::TestStatus iterate(void) override;

protected:
    //! Get a single-sampled image access from a multisampled color buffer with samples packed per pixel
    tcu::ConstPixelBufferAccess getSingleSampledAccess(const void *const imageData, const uint32_t sampleNdx,
                                                       const uint32_t layerNdx);

    //! Sample from an image in a compute shader, storing the result in a color buffer
    void dispatchSampleImage(const std::string &shaderName);

    //! Only draw a multisampled image
    void draw();

    //! For subpass load case draw and fetch must happen within the same render pass.
    void drawAndSampleInputAttachment();

private:
    const TestParams m_params;
    SharedFragmentMaskDevice &m_sharedData;
    WorkingData m_wd;
};

tcu::TestStatus FragmentMaskTestInstance::iterate(void)
{
    const DeviceInterface &vk = m_sharedData.device.getDriver();
    const VkDevice device     = *m_sharedData.device;
    vk::Allocator *allocator  = &m_sharedData.device.getAllocator();

    // Initialize resources
    {
        const VkImageUsageFlags msImageUsage =
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
            (m_params.sampleSource == SAMPLE_SOURCE_SUBPASS_INPUT ? VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT :
                                                                    (VkImageUsageFlagBits)0);
        m_wd.colorImage      = makeImage(vk, device, m_params.colorFormat, m_params.renderSize, m_params.numLayers,
                                         m_params.numColorSamples, msImageUsage);
        m_wd.colorImageAlloc = bindImage(vk, device, *allocator, *m_wd.colorImage, MemoryRequirement::Any);
        m_wd.colorImageView  = makeImageView(
            vk, device, *m_wd.colorImage,
            (m_params.numLayers == 1u ? VK_IMAGE_VIEW_TYPE_2D : VK_IMAGE_VIEW_TYPE_2D_ARRAY), m_params.colorFormat,
            makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, m_params.numLayers));

        m_wd.defaultSampler = makeSampler(vk, device);

        // Color buffer is meant to hold data for all layers and all samples of the image.
        // Data is tightly packed layer by layer, for each pixel all samples are laid out together starting with sample 0.
        // E.g.: pixel(0,0)sample(0)sample(1), pixel(1,0)sample(0)sample(1), ...
        m_wd.colorBufferSize = static_cast<VkDeviceSize>(
            tcu::getPixelSize(mapVkFormat(m_params.colorFormat)) * m_params.renderSize.x() * m_params.renderSize.y() *
            m_params.numLayers * static_cast<uint32_t>(m_params.numColorSamples));
        m_wd.colorBuffer      = makeBuffer(vk, device, m_wd.colorBufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        m_wd.colorBufferAlloc = bindBuffer(vk, device, *allocator, *m_wd.colorBuffer, MemoryRequirement::HostVisible);

        std::memset(m_wd.colorBufferAlloc->getHostPtr(), 0, static_cast<std::size_t>(m_wd.colorBufferSize));
        flushMappedMemoryRange(vk, device, m_wd.colorBufferAlloc->getMemory(), m_wd.colorBufferAlloc->getOffset(),
                               VK_WHOLE_SIZE);

        const std::vector<PositionColor> vertices = genShapes(m_params.colorFormat);
        const VkDeviceSize vertexBufferSize       = static_cast<VkDeviceSize>(sizeof(vertices[0]) * vertices.size());

        m_wd.numVertices       = static_cast<uint32_t>(vertices.size());
        m_wd.vertexBuffer      = makeBuffer(vk, device, vertexBufferSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        m_wd.vertexBufferAlloc = bindBuffer(vk, device, *allocator, *m_wd.vertexBuffer, MemoryRequirement::HostVisible);

        std::memcpy(m_wd.vertexBufferAlloc->getHostPtr(), dataOrNullPtr(vertices),
                    static_cast<std::size_t>(vertexBufferSize));
        flushMappedMemoryRange(vk, device, m_wd.vertexBufferAlloc->getMemory(), m_wd.vertexBufferAlloc->getOffset(),
                               VK_WHOLE_SIZE);
    }

    if (m_params.sampleSource == SAMPLE_SOURCE_SUBPASS_INPUT)
    {
        // Create a multisample image and sample from it
        drawAndSampleInputAttachment();
    }
    else
    {
        // Draw the image, then sample from it in a CS
        draw();
        dispatchSampleImage("comp_fmask_fetch");
    }

    // Copy the result
    std::vector<uint8_t> fmaskFetchColorBuffer(static_cast<uint32_t>(m_wd.colorBufferSize));
    std::memcpy(&fmaskFetchColorBuffer[0], m_wd.colorBufferAlloc->getHostPtr(),
                static_cast<std::size_t>(m_wd.colorBufferSize));

    // Clear the color buffer, just to be sure we're getting the new data
    std::memset(m_wd.colorBufferAlloc->getHostPtr(), 0, static_cast<std::size_t>(m_wd.colorBufferSize));
    flushMappedMemoryRange(vk, device, m_wd.colorBufferAlloc->getMemory(), m_wd.colorBufferAlloc->getOffset(),
                           VK_WHOLE_SIZE);

    // Sample image using the standard texel fetch
    dispatchSampleImage("comp_fetch");

    // Verify the images
    {
        const void *const fmaskResult    = dataOrNullPtr(fmaskFetchColorBuffer);
        const void *const expectedResult = m_wd.colorBufferAlloc->getHostPtr();

        DE_ASSERT(!isFloatFormat(m_params.colorFormat)); // we're using int compare

        // Mismatch, do image compare to pinpoint the failure
        for (uint32_t layerNdx = 0u; layerNdx < m_params.numLayers; ++layerNdx)
            for (uint32_t sampleNdx = 0u; sampleNdx < static_cast<uint32_t>(m_params.numColorSamples); ++sampleNdx)
            {
                const std::string imageName = "layer_" + de::toString(layerNdx) + "_sample_" + de::toString(sampleNdx);
                const std::string imageDesc = "Layer " + de::toString(layerNdx) + " Sample " + de::toString(sampleNdx);
                const tcu::ConstPixelBufferAccess expected =
                    getSingleSampledAccess(expectedResult, sampleNdx, layerNdx);
                const tcu::ConstPixelBufferAccess actual = getSingleSampledAccess(fmaskResult, sampleNdx, layerNdx);
                const UVec4 threshold(0); // should match exactly

                const bool ok =
                    tcu::intThresholdCompare(m_context.getTestContext().getLog(), imageName.c_str(), imageDesc.c_str(),
                                             expected, actual, threshold, tcu::COMPARE_LOG_RESULT);

                if (!ok)
                    return tcu::TestStatus::fail("Some texels were incorrect");
            }
    }

    return tcu::TestStatus::pass("Pass");
}

tcu::ConstPixelBufferAccess FragmentMaskTestInstance::getSingleSampledAccess(const void *const imageData,

                                                                             const uint32_t sampleNdx,
                                                                             const uint32_t layerNdx)
{
    const uint32_t numSamples = static_cast<uint32_t>(m_params.numColorSamples);
    const uint32_t pixelSize  = tcu::getPixelSize(mapVkFormat(m_params.colorFormat));
    const uint32_t rowSize    = pixelSize * m_params.renderSize.x();
    const uint32_t layerSize  = rowSize * m_params.renderSize.y();
    const uint8_t *src =
        static_cast<const uint8_t *>(imageData) + (layerNdx * numSamples * layerSize) + (sampleNdx * pixelSize);
    const tcu::IVec3 size(m_params.renderSize.x(), m_params.renderSize.y(), 1);
    const tcu::IVec3 pitch(numSamples * pixelSize, numSamples * rowSize, numSamples * layerSize);
    return tcu::ConstPixelBufferAccess(mapVkFormat(m_params.colorFormat), size, pitch, src);
}

void FragmentMaskTestInstance::dispatchSampleImage(const std::string &shaderName)
{
    const DeviceInterface &vk = m_sharedData.device.getDriver();
    const VkDevice device     = *m_sharedData.device;

    // Create descriptor set

    const Unique<VkDescriptorSetLayout> descriptorSetLayout(
        DescriptorSetLayoutBuilder()
            .addSingleSamplerBinding(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_COMPUTE_BIT,
                                     &m_wd.defaultSampler.get())
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
            .build(vk, device));

    const Unique<VkDescriptorPool> descriptorPool(
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
            .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u));

    const Unique<VkDescriptorSet> descriptorSet(makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayout));

    {
        const VkDescriptorImageInfo colorImageInfo =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *m_wd.colorImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        const VkDescriptorBufferInfo resultBufferInfo =
            makeDescriptorBufferInfo(*m_wd.colorBuffer, 0ull, m_wd.colorBufferSize);

        DescriptorSetUpdateBuilder builder;

        builder.writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &colorImageInfo);
        builder.writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u),
                            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &resultBufferInfo);

        builder.update(vk, device);
    }

    // Pipeline

    const Unique<VkShaderModule> shaderModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get(shaderName)));
    const Unique<VkPipelineLayout> pipelineLayout(makePipelineLayout(vk, device, *descriptorSetLayout));
    const Unique<VkPipeline> pipeline(makeComputePipeline(vk, device, *pipelineLayout, *shaderModule));

    const Unique<VkCommandPool> cmdPool(createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                                          m_context.getUniversalQueueFamilyIndex()));
    const Unique<VkCommandBuffer> cmdBuffer(makeCommandBuffer(vk, device, *cmdPool));

    beginCommandBuffer(vk, *cmdBuffer);

    vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
    vk.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipelineLayout, 0u, 1u, &descriptorSet.get(),
                             0u, nullptr);

    vk.cmdDispatch(*cmdBuffer, m_params.renderSize.x(), m_params.renderSize.y(), m_params.numLayers);

    {
        const VkBufferMemoryBarrier barrier = {
            VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType    sType;
            nullptr,                                 // const void*        pNext;
            VK_ACCESS_SHADER_WRITE_BIT,              // VkAccessFlags      srcAccessMask;
            VK_ACCESS_HOST_READ_BIT,                 // VkAccessFlags      dstAccessMask;
            VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           srcQueueFamilyIndex;
            VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           dstQueueFamilyIndex;
            *m_wd.colorBuffer,                       // VkBuffer           buffer;
            0ull,                                    // VkDeviceSize       offset;
            VK_WHOLE_SIZE,                           // VkDeviceSize       size;
        };

        vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                              (VkDependencyFlags)0, 0, nullptr, 1u, &barrier, 0u, nullptr);
    }

    VK_CHECK(vk.endCommandBuffer(*cmdBuffer));
    submitCommandsAndWait(vk, device, m_sharedData.getUniversalQueue(m_context), *cmdBuffer);

    invalidateMappedMemoryRange(vk, device, m_wd.colorBufferAlloc->getMemory(), m_wd.colorBufferAlloc->getOffset(),
                                VK_WHOLE_SIZE);
}

void FragmentMaskTestInstance::drawAndSampleInputAttachment()
{
    DE_ASSERT(m_params.numLayers == 1u); // subpass load with single-layer image

    const InstanceInterface &vki          = m_sharedData.device.getInstanceDriver();
    const DeviceInterface &vk             = m_sharedData.device.getDriver();
    const VkPhysicalDevice physicalDevice = m_sharedData.device.getPhysicalDevice();
    const VkDevice device                 = *m_sharedData.device;

    RenderPassWrapper renderPass;

    // Create descriptor set
    const Unique<VkDescriptorSetLayout> descriptorSetLayout(
        DescriptorSetLayoutBuilder()
            .addSingleSamplerBinding(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT,
                                     &m_wd.defaultSampler.get())
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(vk, device));

    const Unique<VkDescriptorPool> descriptorPool(
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
            .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT)
            .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u));

    const Unique<VkDescriptorSet> descriptorSet(makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayout));

    {
        const VkDescriptorImageInfo colorImageInfo =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *m_wd.colorImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        const VkDescriptorBufferInfo bufferInfo = makeDescriptorBufferInfo(*m_wd.colorBuffer, 0u, m_wd.colorBufferSize);

        DescriptorSetUpdateBuilder builder;

        builder.writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &colorImageInfo);
        builder.writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u),
                            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufferInfo);

        if (m_params.sampleSource == SAMPLE_SOURCE_SUBPASS_INPUT)
            builder.writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(2u),
                                VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &colorImageInfo);

        builder.update(vk, device);
    }

    // Create a render pass and a framebuffer
    {
        std::vector<VkSubpassDescription> subpasses;
        std::vector<VkSubpassDependency> subpassDependencies;
        std::vector<VkImage> images;
        std::vector<VkImageView> attachments;
        std::vector<VkAttachmentDescription> attachmentDescriptions;
        std::vector<VkAttachmentReference> attachmentReferences;

        // Reserve capacity to avoid invalidating pointers to elements
        attachmentReferences.reserve(2); // color image + input attachment

        // Create a MS draw subpass
        {
            images.push_back(*m_wd.colorImage);
            attachments.push_back(*m_wd.colorImageView);

            attachmentDescriptions.push_back(
                makeAttachmentDescription((VkAttachmentDescriptionFlags)0,  // VkAttachmentDescriptionFlags flags;
                                          m_params.colorFormat,             // VkFormat format;
                                          m_params.numColorSamples,         // VkSampleCountFlagBits samples;
                                          VK_ATTACHMENT_LOAD_OP_CLEAR,      // VkAttachmentLoadOp loadOp;
                                          VK_ATTACHMENT_STORE_OP_STORE,     // VkAttachmentStoreOp storeOp;
                                          VK_ATTACHMENT_LOAD_OP_DONT_CARE,  // VkAttachmentLoadOp stencilLoadOp;
                                          VK_ATTACHMENT_STORE_OP_DONT_CARE, // VkAttachmentStoreOp stencilStoreOp;
                                          VK_IMAGE_LAYOUT_UNDEFINED,        // VkImageLayout initialLayout;
                                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL // VkImageLayout finalLayout;
                                          ));

            attachmentReferences.push_back(makeAttachmentReference(static_cast<uint32_t>(attachmentReferences.size()),
                                                                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL));
            const VkAttachmentReference *colorRef = &attachmentReferences.back();

            const VkSubpassDescription subpassDescription = {
                (VkSubpassDescriptionFlags)0,    // VkSubpassDescriptionFlags       flags;
                VK_PIPELINE_BIND_POINT_GRAPHICS, // VkPipelineBindPoint             pipelineBindPoint;
                0u,                              // uint32_t                        inputAttachmentCount;
                nullptr,                         // const VkAttachmentReference*    pInputAttachments;
                1u,                              // uint32_t                        colorAttachmentCount;
                colorRef,                        // const VkAttachmentReference*    pColorAttachments;
                nullptr,                         // const VkAttachmentReference*    pResolveAttachments;
                nullptr,                         // const VkAttachmentReference*    pDepthStencilAttachment;
                0u,                              // uint32_t                        preserveAttachmentCount;
                nullptr,                         // const uint32_t*                 pPreserveAttachments;
            };

            subpasses.push_back(subpassDescription);
        }

        // Create a sampling subpass
        {
            attachmentReferences.push_back(makeAttachmentReference(0u, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL));
            const VkAttachmentReference *inputRef = &attachmentReferences.back();

            // No color attachment, side effects only
            VkSubpassDescription subpassDescription = {
                (VkSubpassDescriptionFlags)0,    // VkSubpassDescriptionFlags       flags;
                VK_PIPELINE_BIND_POINT_GRAPHICS, // VkPipelineBindPoint             pipelineBindPoint;
                1u,                              // uint32_t                        inputAttachmentCount;
                inputRef,                        // const VkAttachmentReference*    pInputAttachments;
                0u,                              // uint32_t                        colorAttachmentCount;
                nullptr,                         // const VkAttachmentReference*    pColorAttachments;
                nullptr,                         // const VkAttachmentReference*    pResolveAttachments;
                nullptr,                         // const VkAttachmentReference*    pDepthStencilAttachment;
                0u,                              // uint32_t                        preserveAttachmentCount;
                nullptr,                         // const uint32_t*                 pPreserveAttachments;
            };

            subpasses.push_back(subpassDescription);
        }

        // Serialize the subpasses
        {
            const VkAccessFlags dstAccessMask =
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            const VkSubpassDependency dependency = {
                0u, // uint32_t                srcSubpass;
                1u, // uint32_t                dstSubpass;
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, // VkPipelineStageFlags    srcStageMask;
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, // VkPipelineStageFlags    dstStageMask;
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,              // VkAccessFlags           srcAccessMask;
                dstAccessMask,                                     // VkAccessFlags           dstAccessMask;
                VK_DEPENDENCY_BY_REGION_BIT,                       // VkDependencyFlags       dependencyFlags;
            };
            subpassDependencies.push_back(dependency);
        }

        VkRenderPassCreateInfo renderPassInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,            // VkStructureType sType;
            nullptr,                                              // const void* pNext;
            (VkRenderPassCreateFlags)0,                           // VkRenderPassCreateFlags flags;
            static_cast<uint32_t>(attachmentDescriptions.size()), // uint32_t attachmentCount;
            dataOrNullPtr(attachmentDescriptions),                // const VkAttachmentDescription* pAttachments;
            static_cast<uint32_t>(subpasses.size()),              // uint32_t subpassCount;
            dataOrNullPtr(subpasses),                             // const VkSubpassDescription* pSubpasses;
            static_cast<uint32_t>(subpassDependencies.size()),    // uint32_t dependencyCount;
            dataOrNullPtr(subpassDependencies),                   // const VkSubpassDependency* pDependencies;
        };

        renderPass = RenderPassWrapper(m_params.pipelineConstructionType, vk, device, &renderPassInfo);
        renderPass.createFramebuffer(vk, device, static_cast<uint32_t>(attachments.size()), dataOrNullPtr(images),
                                     dataOrNullPtr(attachments), m_params.renderSize.x(), m_params.renderSize.y());
    }

    const std::vector<VkViewport> viewports{makeViewport(m_params.renderSize)};
    const std::vector<VkRect2D> scissors{makeRect2D(m_params.renderSize)};

    VkPipelineMultisampleStateCreateInfo multisampleStateInfo{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                  // const void* pNext;
        (VkPipelineMultisampleStateCreateFlags)0,                 // VkPipelineMultisampleStateCreateFlags flags;
        m_params.numColorSamples,                                 // VkSampleCountFlagBits rasterizationSamples;
        VK_FALSE,                                                 // VkBool32 sampleShadingEnable;
        1.0f,                                                     // float minSampleShading;
        nullptr,                                                  // const VkSampleMask* pSampleMask;
        VK_FALSE,                                                 // VkBool32 alphaToCoverageEnable;
        VK_FALSE                                                  // VkBool32 alphaToOneEnable;
    };

    const VkPipelineColorBlendAttachmentState defaultBlendAttachmentState{
        VK_FALSE,             // VkBool32 blendEnable;
        VK_BLEND_FACTOR_ONE,  // VkBlendFactor srcColorBlendFactor;
        VK_BLEND_FACTOR_ZERO, // VkBlendFactor dstColorBlendFactor;
        VK_BLEND_OP_ADD,      // VkBlendOp colorBlendOp;
        VK_BLEND_FACTOR_ONE,  // VkBlendFactor srcAlphaBlendFactor;
        VK_BLEND_FACTOR_ZERO, // VkBlendFactor dstAlphaBlendFactor;
        VK_BLEND_OP_ADD,      // VkBlendOp alphaBlendOp;
        0xf,                  // VkColorComponentFlags colorWriteMask;
    };

    VkPipelineColorBlendStateCreateInfo colorBlendStateInfo{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                  // const void* pNext;
        (VkPipelineColorBlendStateCreateFlags)0,                  // VkPipelineColorBlendStateCreateFlags flags;
        VK_FALSE,                                                 // VkBool32 logicOpEnable;
        VK_LOGIC_OP_COPY,                                         // VkLogicOp logicOp;
        1u,                                                       // uint32_t attachmentCount;
        &defaultBlendAttachmentState, // const VkPipelineColorBlendAttachmentState* pAttachments;
        {0.0f, 0.0f, 0.0f, 0.0f},     // float blendConstants[4];
    };

    const ShaderWrapper vertexModuleDraw(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("vert")));
    const ShaderWrapper fragmentModuleDraw(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("frag")));

    // Create pipelines for MS draw
    const PipelineLayoutWrapper pipelineLayout(m_params.pipelineConstructionType, vk, device, *descriptorSetLayout);
    GraphicsPipelineWrapper pipelineDraw(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                         m_params.pipelineConstructionType);
    {
        // Vertex attributes: position and color
        VkVertexInputBindingDescription vertexInputBindingDescriptions =
            makeVertexInputBindingDescription(0u, sizeof(PositionColor), VK_VERTEX_INPUT_RATE_VERTEX);
        std::vector<VkVertexInputAttributeDescription> vertexInputAttributeDescriptions{
            makeVertexInputAttributeDescription(0u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, 0u),
            makeVertexInputAttributeDescription(1u, 0u, getVertexInputColorFormat(m_params.colorFormat), sizeof(Vec4))};

        const VkPipelineVertexInputStateCreateInfo vertexInputStateInfo{
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, // VkStructureType sType;
            nullptr,                                                   // const void* pNext;
            (VkPipelineVertexInputStateCreateFlags)0,                  // VkPipelineVertexInputStateCreateFlags flags;
            1u,                                                        // uint32_t vertexBindingDescriptionCount;
            &vertexInputBindingDescriptions, // const VkVertexInputBindingDescription* pVertexBindingDescriptions;
            static_cast<uint32_t>(vertexInputAttributeDescriptions.size()), // uint32_t vertexAttributeDescriptionCount;
            vertexInputAttributeDescriptions
                .data(), // const VkVertexInputAttributeDescription* pVertexAttributeDescriptions;
        };

        pipelineDraw.setDefaultRasterizationState()
            .setDefaultDepthStencilState()
            .setupVertexInputState(&vertexInputStateInfo)
            .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, *renderPass, 0u, vertexModuleDraw)
            .setupFragmentShaderState(pipelineLayout, *renderPass, 0u, fragmentModuleDraw, nullptr,
                                      &multisampleStateInfo)
            .setupFragmentOutputState(*renderPass, 0u, &colorBlendStateInfo, &multisampleStateInfo)
            .setMonolithicPipelineLayout(pipelineLayout)
            .buildPipeline();
    }

    // Sampling pass is single-sampled, output to storage buffer
    const ShaderWrapper vertexModuleSample(
        ShaderWrapper(vk, device, m_context.getBinaryCollection().get("vert_full"), 0u));
    const ShaderWrapper fragmentModuleSample(
        ShaderWrapper(vk, device, m_context.getBinaryCollection().get("frag_fmask_fetch"), 0u));

    // Sampling pipeline
    GraphicsPipelineWrapper pipelineSample(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                           m_params.pipelineConstructionType);
    {
        VkPipelineVertexInputStateCreateInfo vertexInputStateInfo;
        std::memset(&vertexInputStateInfo, 0, sizeof(vertexInputStateInfo));
        vertexInputStateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

        multisampleStateInfo.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        colorBlendStateInfo.attachmentCount       = 0u;

        pipelineSample.setDefaultRasterizationState()
            .setDefaultDepthStencilState()
            .setupVertexInputState(&vertexInputStateInfo)
            .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, *renderPass, 1u, vertexModuleSample)
            .setupFragmentShaderState(pipelineLayout, *renderPass, 1u, fragmentModuleSample, nullptr,
                                      &multisampleStateInfo)
            .setupFragmentOutputState(*renderPass, 1u, &colorBlendStateInfo, &multisampleStateInfo)
            .setMonolithicPipelineLayout(pipelineLayout)
            .buildPipeline();
    }

    const Unique<VkCommandPool> cmdPool(createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                                          m_context.getUniversalQueueFamilyIndex()));
    const Unique<VkCommandBuffer> cmdBuffer(makeCommandBuffer(vk, device, *cmdPool));

    beginCommandBuffer(vk, *cmdBuffer);

    {
        // Generate clear values
        std::vector<VkClearValue> clearValues = genClearValues(m_params.colorFormat, m_params.numLayers);

        const VkRect2D renderArea = {{0u, 0u}, {m_params.renderSize.x(), m_params.renderSize.y()}};
        renderPass.begin(vk, *cmdBuffer, renderArea, static_cast<uint32_t>(clearValues.size()),
                         dataOrNullPtr(clearValues));
    }

    vk.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipelineLayout, 0u, 1u, &descriptorSet.get(),
                             0u, nullptr);

    {
        const VkDeviceSize vertexBufferOffset = 0ull;
        vk.cmdBindVertexBuffers(*cmdBuffer, 0u, 1u, &m_wd.vertexBuffer.get(), &vertexBufferOffset);
    }

    pipelineDraw.bind(*cmdBuffer);
    vk.cmdDraw(*cmdBuffer, m_wd.numVertices, 1u, 0u, 0u);

    renderPass.nextSubpass(vk, *cmdBuffer, VK_SUBPASS_CONTENTS_INLINE);

    pipelineSample.bind(*cmdBuffer);
    vk.cmdDraw(*cmdBuffer, 3u, 1u, 0u, 0u); // fill the framebuffer, geometry defined in the VS

    renderPass.end(vk, *cmdBuffer);

    // Buffer write barrier
    {
        const VkBufferMemoryBarrier barrier = {
            VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType    sType;
            nullptr,                                 // const void*        pNext;
            VK_ACCESS_SHADER_WRITE_BIT,              // VkAccessFlags      srcAccessMask;
            VK_ACCESS_HOST_READ_BIT,                 // VkAccessFlags      dstAccessMask;
            VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           srcQueueFamilyIndex;
            VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           dstQueueFamilyIndex;
            *m_wd.colorBuffer,                       // VkBuffer           buffer;
            0ull,                                    // VkDeviceSize       offset;
            VK_WHOLE_SIZE,                           // VkDeviceSize       size;
        };

        vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                              (VkDependencyFlags)0, 0u, nullptr, 1u, &barrier, 0u, nullptr);
    }

    VK_CHECK(vk.endCommandBuffer(*cmdBuffer));
    submitCommandsAndWait(vk, device, m_sharedData.getUniversalQueue(m_context), *cmdBuffer);

    invalidateMappedMemoryRange(vk, device, m_wd.colorBufferAlloc->getMemory(), m_wd.colorBufferAlloc->getOffset(),
                                VK_WHOLE_SIZE);
}

void FragmentMaskTestInstance::draw()
{
    const InstanceInterface &vki          = m_sharedData.device.getInstanceDriver();
    const DeviceInterface &vk             = m_sharedData.device.getDriver();
    const VkPhysicalDevice physicalDevice = m_sharedData.device.getPhysicalDevice();
    const VkDevice device                 = *m_sharedData.device;

    std::vector<ImageViewSp> imageViews;
    RenderPassWrapper renderPass;

    // Create color attachments
    for (uint32_t layerNdx = 0u; layerNdx < m_params.numLayers; ++layerNdx)
    {
        imageViews.push_back(ImageViewSp(new Unique<VkImageView>(
            makeImageView(vk, device, *m_wd.colorImage, VK_IMAGE_VIEW_TYPE_2D, m_params.colorFormat,
                          makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, layerNdx, 1u)))));
    }

    // Create a render pass and a framebuffer
    {
        std::vector<VkSubpassDescription> subpasses;
        std::vector<VkImage> images;
        std::vector<VkImageView> attachments;
        std::vector<VkAttachmentDescription> attachmentDescriptions;
        std::vector<VkAttachmentReference> attachmentReferences;

        // Reserve capacity to avoid invalidating pointers to elements
        attachmentReferences.reserve(m_params.numLayers);

        // Create MS draw subpasses
        for (uint32_t layerNdx = 0u; layerNdx < m_params.numLayers; ++layerNdx)
        {
            images.push_back(*m_wd.colorImage);
            attachments.push_back(**imageViews[layerNdx]);

            attachmentDescriptions.push_back(
                makeAttachmentDescription((VkAttachmentDescriptionFlags)0,  // VkAttachmentDescriptionFlags flags;
                                          m_params.colorFormat,             // VkFormat format;
                                          m_params.numColorSamples,         // VkSampleCountFlagBits samples;
                                          VK_ATTACHMENT_LOAD_OP_CLEAR,      // VkAttachmentLoadOp loadOp;
                                          VK_ATTACHMENT_STORE_OP_STORE,     // VkAttachmentStoreOp storeOp;
                                          VK_ATTACHMENT_LOAD_OP_DONT_CARE,  // VkAttachmentLoadOp stencilLoadOp;
                                          VK_ATTACHMENT_STORE_OP_DONT_CARE, // VkAttachmentStoreOp stencilStoreOp;
                                          VK_IMAGE_LAYOUT_UNDEFINED,        // VkImageLayout initialLayout;
                                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL // VkImageLayout finalLayout;
                                          ));

            attachmentReferences.push_back(makeAttachmentReference(static_cast<uint32_t>(attachmentReferences.size()),
                                                                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL));
            const VkAttachmentReference *colorRef = &attachmentReferences.back();

            const VkSubpassDescription subpassDescription = {
                (VkSubpassDescriptionFlags)0,    // VkSubpassDescriptionFlags       flags;
                VK_PIPELINE_BIND_POINT_GRAPHICS, // VkPipelineBindPoint             pipelineBindPoint;
                0u,                              // uint32_t                        inputAttachmentCount;
                nullptr,                         // const VkAttachmentReference*    pInputAttachments;
                1u,                              // uint32_t                        colorAttachmentCount;
                colorRef,                        // const VkAttachmentReference*    pColorAttachments;
                nullptr,                         // const VkAttachmentReference*    pResolveAttachments;
                nullptr,                         // const VkAttachmentReference*    pDepthStencilAttachment;
                0u,                              // uint32_t                        preserveAttachmentCount;
                nullptr,                         // const uint32_t*                 pPreserveAttachments;
            };

            subpasses.push_back(subpassDescription);
        }

        // All MS image drawing subpasses are independent
        VkRenderPassCreateInfo renderPassInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,            // VkStructureType sType;
            nullptr,                                              // const void* pNext;
            (VkRenderPassCreateFlags)0,                           // VkRenderPassCreateFlags flags;
            static_cast<uint32_t>(attachmentDescriptions.size()), // uint32_t attachmentCount;
            dataOrNullPtr(attachmentDescriptions),                // const VkAttachmentDescription* pAttachments;
            static_cast<uint32_t>(subpasses.size()),              // uint32_t subpassCount;
            dataOrNullPtr(subpasses),                             // const VkSubpassDescription* pSubpasses;
            0u,                                                   // uint32_t dependencyCount;
            nullptr,                                              // const VkSubpassDependency* pDependencies;
        };

        renderPass = RenderPassWrapper(m_params.pipelineConstructionType, vk, device, &renderPassInfo);
        renderPass.createFramebuffer(vk, device, static_cast<uint32_t>(attachments.size()), dataOrNullPtr(images),
                                     dataOrNullPtr(attachments), m_params.renderSize.x(), m_params.renderSize.y());
    }

    const PipelineLayoutWrapper pipelineLayout(m_params.pipelineConstructionType, vk, device);
    const ShaderWrapper vertexModuleDraw(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("vert"), 0u));
    const ShaderWrapper fragmentModuleDraw(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("frag"), 0u));

    // Vertex attributes: position and color
    VkVertexInputBindingDescription vertexInputBindingDescriptions =
        makeVertexInputBindingDescription(0u, sizeof(PositionColor), VK_VERTEX_INPUT_RATE_VERTEX);
    std::vector<VkVertexInputAttributeDescription> vertexInputAttributeDescriptions{
        makeVertexInputAttributeDescription(0u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, 0u),
        makeVertexInputAttributeDescription(1u, 0u, getVertexInputColorFormat(m_params.colorFormat), sizeof(Vec4))};

    const VkPipelineVertexInputStateCreateInfo vertexInputStateInfo{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                   // const void* pNext;
        (VkPipelineVertexInputStateCreateFlags)0,                  // VkPipelineVertexInputStateCreateFlags flags;
        1u,                                                        // uint32_t vertexBindingDescriptionCount;
        &vertexInputBindingDescriptions, // const VkVertexInputBindingDescription* pVertexBindingDescriptions;
        static_cast<uint32_t>(vertexInputAttributeDescriptions.size()), // uint32_t vertexAttributeDescriptionCount;
        vertexInputAttributeDescriptions
            .data(), // const VkVertexInputAttributeDescription* pVertexAttributeDescriptions;
    };

    const std::vector<VkViewport> viewports{makeViewport(m_params.renderSize)};
    const std::vector<VkRect2D> scissors{makeRect2D(m_params.renderSize)};

    const VkPipelineMultisampleStateCreateInfo multisampleStateInfo{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                  // const void* pNext;
        (VkPipelineMultisampleStateCreateFlags)0,                 // VkPipelineMultisampleStateCreateFlags flags;
        m_params.numColorSamples,                                 // VkSampleCountFlagBits rasterizationSamples;
        VK_FALSE,                                                 // VkBool32 sampleShadingEnable;
        1.0f,                                                     // float minSampleShading;
        nullptr,                                                  // const VkSampleMask* pSampleMask;
        VK_FALSE,                                                 // VkBool32 alphaToCoverageEnable;
        VK_FALSE                                                  // VkBool32 alphaToOneEnable;
    };

    const VkPipelineColorBlendAttachmentState defaultBlendAttachmentState{
        VK_FALSE,             // VkBool32 blendEnable;
        VK_BLEND_FACTOR_ONE,  // VkBlendFactor srcColorBlendFactor;
        VK_BLEND_FACTOR_ZERO, // VkBlendFactor dstColorBlendFactor;
        VK_BLEND_OP_ADD,      // VkBlendOp colorBlendOp;
        VK_BLEND_FACTOR_ONE,  // VkBlendFactor srcAlphaBlendFactor;
        VK_BLEND_FACTOR_ZERO, // VkBlendFactor dstAlphaBlendFactor;
        VK_BLEND_OP_ADD,      // VkBlendOp alphaBlendOp;
        0xf,                  // VkColorComponentFlags colorWriteMask;
    };

    VkPipelineColorBlendStateCreateInfo colorBlendStateInfo{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                  // const void* pNext;
        (VkPipelineColorBlendStateCreateFlags)0,                  // VkPipelineColorBlendStateCreateFlags flags;
        VK_FALSE,                                                 // VkBool32 logicOpEnable;
        VK_LOGIC_OP_COPY,                                         // VkLogicOp logicOp;
        1u,                                                       // uint32_t attachmentCount;
        &defaultBlendAttachmentState, // const VkPipelineColorBlendAttachmentState* pAttachments;
        {0.0f, 0.0f, 0.0f, 0.0f},     // float blendConstants[4];
    };

    // Create pipelines for MS draw
    std::vector<GraphicsPipelineWrapper> pipelines;
    pipelines.reserve(m_params.numLayers);
    for (uint32_t layerNdx = 0u; layerNdx < m_params.numLayers; ++layerNdx)
    {
        pipelines.emplace_back(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                               m_params.pipelineConstructionType);
        pipelines.back()
            .setDefaultRasterizationState()
            .setDefaultColorBlendState()
            .setDefaultDepthStencilState()
            .setupVertexInputState(&vertexInputStateInfo)
            .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, *renderPass, layerNdx,
                                              vertexModuleDraw)
            .setupFragmentShaderState(pipelineLayout, *renderPass, layerNdx, fragmentModuleDraw, nullptr,
                                      &multisampleStateInfo)
            .setupFragmentOutputState(*renderPass, layerNdx, &colorBlendStateInfo, &multisampleStateInfo)
            .setMonolithicPipelineLayout(pipelineLayout)
            .buildPipeline();
    }

    const Unique<VkCommandPool> cmdPool(createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                                          m_context.getUniversalQueueFamilyIndex()));
    const Unique<VkCommandBuffer> cmdBuffer(makeCommandBuffer(vk, device, *cmdPool));

    beginCommandBuffer(vk, *cmdBuffer);

    {
        // Generate clear values
        std::vector<VkClearValue> clearValues = genClearValues(m_params.colorFormat, m_params.numLayers);

        const VkRect2D renderArea = {{0u, 0u}, {m_params.renderSize.x(), m_params.renderSize.y()}};

        renderPass.begin(vk, *cmdBuffer, renderArea, static_cast<uint32_t>(clearValues.size()),
                         dataOrNullPtr(clearValues));
    }

    {
        const VkDeviceSize vertexBufferOffset = 0ull;
        vk.cmdBindVertexBuffers(*cmdBuffer, 0u, 1u, &m_wd.vertexBuffer.get(), &vertexBufferOffset);
    }

    for (uint32_t layerNdx = 0u; layerNdx < m_params.numLayers; ++layerNdx)
    {
        if (layerNdx != 0u)
            renderPass.nextSubpass(vk, *cmdBuffer, VK_SUBPASS_CONTENTS_INLINE);

        pipelines[layerNdx].bind(*cmdBuffer);
        vk.cmdDraw(*cmdBuffer, m_wd.numVertices, 1u, 0u,
                   layerNdx); // pass instance index to slightly change geometry per layer
    }

    renderPass.end(vk, *cmdBuffer);

    VK_CHECK(vk.endCommandBuffer(*cmdBuffer));
    submitCommandsAndWait(vk, device, m_sharedData.getUniversalQueue(m_context), *cmdBuffer);
}

class FragmentMaskTestCase : public TestCase
{
public:
    FragmentMaskTestCase(tcu::TestContext &testCtx, const std::string &name, const TestParams &params)
        : TestCase(testCtx, name)
        , m_params(params)
    {
    }

    void checkSupport(Context &context) const override;
    void initPrograms(SourceCollections &programCollection) const override;

    TestInstance *createInstance(Context &context) const override
    {
        auto &sharedData = tcu::retrieveSharedResource<SharedFragmentMaskDevice>(this);
        sharedData.setup(context);
        return new FragmentMaskTestInstance(context, m_params, sharedData);
    }

private:
    const TestParams m_params;
};

void FragmentMaskTestCase::checkSupport(Context &context) const
{
    const auto &vki           = context.getInstanceInterface();
    const auto physicalDevice = context.getPhysicalDevice();

    context.requireInstanceFunctionality("VK_KHR_get_physical_device_properties2");

    const auto &supportedExtensions = enumerateCachedDeviceExtensionProperties(vki, physicalDevice);
    if (!isExtensionStructSupported(supportedExtensions, RequiredExtension("VK_AMD_shader_fragment_mask")))
        TCU_THROW(NotSupportedError, "VK_AMD_shader_fragment_mask not supported");

    const auto &limits = context.getDeviceProperties().limits;

    if ((limits.framebufferColorSampleCounts & m_params.numColorSamples) == 0u)
        TCU_THROW(NotSupportedError, "framebufferColorSampleCounts: sample count not supported");

    if ((isIntFormat(m_params.colorFormat) || isUintFormat(m_params.colorFormat)))
    {
        if ((limits.sampledImageIntegerSampleCounts & m_params.numColorSamples) == 0u)
            TCU_THROW(NotSupportedError, "sampledImageIntegerSampleCounts: sample count not supported");
    }
    else
    {
        if ((limits.sampledImageColorSampleCounts & m_params.numColorSamples) == 0u)
            TCU_THROW(NotSupportedError, "sampledImageColorSampleCounts: sample count not supported");
    }

    // In the subpass input case we have to store fetch results into a buffer for subsequent verification in a compute shader.
    const bool requireFragmentStores = (m_params.sampleSource == SAMPLE_SOURCE_SUBPASS_INPUT);

    if (requireFragmentStores)
    {
        if (!context.getDeviceFeatures().fragmentStoresAndAtomics)
            TCU_THROW(NotSupportedError, "fragmentStoresAndAtomics: feature not supported");
    }

    checkPipelineConstructionRequirements(vki, physicalDevice, m_params.pipelineConstructionType);
}

void FragmentMaskTestCase::initPrograms(SourceCollections &programCollection) const
{
    std::string colorType;            //!< color pixel type used by image functions
    std::string colorBufferType;      //!< packed pixel type as stored in a ssbo
    std::string colorBufferPack;      //!< a cast or a function call when writing back color format to the ssbo
    std::string colorFragInQualifier; //!< fragment shader color input qualifier
    std::string samplerPrefix;        //!< u, i, or empty

    switch (m_params.colorFormat)
    {
    case VK_FORMAT_R8G8B8A8_UNORM:
        colorType       = "vec4";
        colorBufferType = "uint";
        colorBufferPack = "packUnorm4x8";
        break;

    case VK_FORMAT_R32_UINT:
        colorType            = "uint";
        colorBufferType      = "uint";
        colorBufferPack      = colorBufferType;
        colorFragInQualifier = "flat";
        samplerPrefix        = "u";
        break;

    case VK_FORMAT_R32_SINT:
        colorType            = "int";
        colorBufferType      = "int";
        colorBufferPack      = colorBufferType;
        colorFragInQualifier = "flat";
        samplerPrefix        = "i";
        break;

    default:
        DE_FATAL("initPrograms not handled for this color format");
        break;
    }

    // Vertex shader - position and color
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) in  vec4 in_position;\n"
            << "layout(location = 1) in  " << colorType << " in_color;\n"
            << "layout(location = 0) out " << colorType << " o_color;\n"
            << "\n"
            << "out gl_PerVertex {\n"
            << "    vec4 gl_Position;\n"
            << "};\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            // Introduce a variance in geometry per instance index which maps to the image layer
            << "    float a   = 0.25 * float(gl_InstanceIndex);\n"
            << "    mat3 rm   = mat3( cos(a), sin(a), 0.0,\n"
            << "                     -sin(a), cos(a), 0.0,\n"
            << "                         0.0,    0.0, 1.0);\n"
            << "    vec2 rpos = (rm * vec3(in_position.xy, 1.0)).xy;\n"
            << "\n"
            << "    gl_Position = vec4(rpos, in_position.zw);\n"
            << "    o_color     = in_color;\n"
            << "}\n";

        programCollection.glslSources.add("vert") << glu::VertexSource(src.str());
    }

    // Vertex shader - no vertex data, fill viewport with one primitive
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "out gl_PerVertex {\n"
            << "    vec4 gl_Position;\n"
            << "};\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            // Specify an oversized triangle covering the whole viewport.
            << "    switch (gl_VertexIndex)\n"
            << "    {\n"
            << "        case 0:\n"
            << "            gl_Position = vec4(-1.0, -1.0, 0.0, 1.0);\n"
            << "            break;\n"
            << "        case 1:\n"
            << "            gl_Position = vec4(-1.0,  3.0, 0.0, 1.0);\n"
            << "            break;\n"
            << "        case 2:\n"
            << "            gl_Position = vec4( 3.0, -1.0, 0.0, 1.0);\n"
            << "            break;\n"
            << "    }\n"
            << "}\n";

        programCollection.glslSources.add("vert_full") << glu::VertexSource(src.str());
    }

    // Fragment shader - output color from VS
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) in " << colorFragInQualifier << " " << colorType << " in_color;\n"
            << "layout(location = 0) out " << colorType << " o_color;\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    o_color = in_color;\n"
            << "}\n";

        programCollection.glslSources.add("frag") << glu::FragmentSource(src.str());
    }

    // Fragment shader - FMASK fetch from an input attachment
    if (m_params.sampleSource == SAMPLE_SOURCE_SUBPASS_INPUT)
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "#extension GL_AMD_shader_fragment_mask : enable\n"
            << "\n"
            << "layout(set = 0, binding = 0) uniform " << samplerPrefix << "sampler2DMS"
            << (m_params.numLayers > 1 ? "Array" : "") << " u_image;\n"
            << "layout(set = 0, binding = 1, std430) writeonly buffer ColorOutput {\n"
            << "    " << colorBufferType << " color[];\n"
            << "} sb_out;\n"
            << "layout(input_attachment_index = 0, set = 0, binding = 2) uniform " << samplerPrefix << "subpassInputMS"
            << " input_attach;\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    ivec2 p            = ivec2(gl_FragCoord.xy);\n"
            << "    int   width        = " << m_params.renderSize.x() << ";\n"
            << "    int   numSamples   = " << static_cast<uint32_t>(m_params.numColorSamples) << ";\n"
            << "    int   colorOutNdx  = numSamples * (p.x + width * p.y);\n"
            << "\n"
            << "    uint mask = fragmentMaskFetchAMD(input_attach);\n"
            << "    for (int sampleNdx = 0; sampleNdx < numSamples; ++sampleNdx)\n"
            << "    {\n"
            << "        int fragNdx = int((mask >> (4 * sampleNdx)) & 0xf);\n"
            << "        " << samplerPrefix << "vec4 color = fragmentFetchAMD(input_attach, fragNdx);\n"
            << "        sb_out.color[colorOutNdx + sampleNdx] = " << colorBufferPack << "(color);\n"
            << "    }\n"
            << "}\n";

        programCollection.glslSources.add("frag_fmask_fetch") << glu::FragmentSource(src.str());
    }

    // Generate compute shaders
    const struct ComputeShaderParams
    {
        const char *name;
        bool isFmaskFetch;
        bool enabled;
    } computeShaders[] = {
        // name                    // FMASK?    // enabled?
        {
            "comp_fetch",
            false,
            true,
        },
        {"comp_fmask_fetch", true, (m_params.sampleSource != SAMPLE_SOURCE_SUBPASS_INPUT)},
    };

    for (const ComputeShaderParams *pShaderParams = computeShaders; pShaderParams != DE_ARRAY_END(computeShaders);
         ++pShaderParams)
        if (pShaderParams->enabled)
        {
            const std::string samplingPos =
                (m_params.numLayers == 1 ? "ivec2(gl_WorkGroupID.xy)" : "ivec3(gl_WorkGroupID)");
            std::ostringstream src;
            src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
                << (pShaderParams->isFmaskFetch ? "#extension GL_AMD_shader_fragment_mask : enable\n" : "")
                << "#define NUM_SAMPLES " << static_cast<uint32_t>(m_params.numColorSamples) << "\n"
                << "\n"
                << "layout(local_size_x = NUM_SAMPLES) in;\n" // one work group per pixel, each sample gets a local invocation
                << "\n"
                << "layout(set = 0, binding = 0) uniform " << samplerPrefix << "sampler2DMS"
                << (m_params.numLayers > 1 ? "Array" : "") << " u_image;\n"
                << "layout(set = 0, binding = 1, std430) writeonly buffer ColorOutput {\n"
                << "    " << colorBufferType << " color[];\n"
                << "} sb_out;\n"
                << "\n"
                << "void main(void)\n"
                << "{\n"
                << "    int sampleNdx   = int(gl_LocalInvocationID.x);\n"
                << "    int colorOutNdx = NUM_SAMPLES * int(gl_WorkGroupID.x +\n"
                << "                                        gl_WorkGroupID.y * gl_NumWorkGroups.x +\n"
                << "                                        gl_WorkGroupID.z * gl_NumWorkGroups.x * "
                   "gl_NumWorkGroups.y);\n"
                << "\n";
            if (pShaderParams->isFmaskFetch)
            {
                src << "    uint  mask    = fragmentMaskFetchAMD(u_image, " << samplingPos << ");\n"
                    << "    int   fragNdx = int((mask >> (4 * sampleNdx)) & 0xf);\n"
                    << "    " << samplerPrefix << "vec4 color = fragmentFetchAMD(u_image, " << samplingPos
                    << ", fragNdx);\n"
                    << "    sb_out.color[colorOutNdx + sampleNdx] = " << colorBufferPack << "(color);\n";
            }
            else
            {
                src << "    " << samplerPrefix << "vec4 color = texelFetch(u_image, " << samplingPos
                    << ", sampleNdx);\n"
                    << "    sb_out.color[colorOutNdx + sampleNdx] = " << colorBufferPack << "(color);\n";
            }
            src << "}\n";

            programCollection.glslSources.add(pShaderParams->name) << glu::ComputeSource(src.str());
        }
}

// Access raw texel values in a compressed MSAA surface
class ShaderFragmentMaskTestGroup : public tcu::TestCaseGroup
{
public:
    ShaderFragmentMaskTestGroup(tcu::TestContext &testCtx, PipelineConstructionType pipelineConstructionType)
        : tcu::TestCaseGroup(testCtx, "shader_fragment_mask")
        , m_pipelineConstructionType(pipelineConstructionType)
    {
    }

    void init(void) override;

private:
    const PipelineConstructionType m_pipelineConstructionType;
};

void ShaderFragmentMaskTestGroup::init(void)
{
    setSharedResource(std::make_unique<SharedFragmentMaskDevice>());

    // Per spec, the following formats must support color attachment and sampled image
    const VkFormat colorFormats[]{
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_FORMAT_R32_UINT,
        VK_FORMAT_R32_SINT,
    };

    const VkSampleCountFlagBits sampleCounts[]{
        VK_SAMPLE_COUNT_2_BIT,
        VK_SAMPLE_COUNT_4_BIT,
        VK_SAMPLE_COUNT_8_BIT,
        VK_SAMPLE_COUNT_16_BIT,
    };

    const struct SourceCase
    {
        const char *name;
        uint32_t numLayers;
        SampleSource sampleSource;
    } sourceCases[] = {
        {"image_2d", 1u, SAMPLE_SOURCE_IMAGE},
        {"image_2d_array", 3u, SAMPLE_SOURCE_IMAGE},
        {"subpass_input", 1u, SAMPLE_SOURCE_SUBPASS_INPUT},
    };

    // Test 1: Compare fragments fetched via FMASK and an ordinary texel fetch
    {
        for (const auto sampleCount : sampleCounts)
        {
            MovePtr<tcu::TestCaseGroup> sampleCountGroup(
                new tcu::TestCaseGroup(getTestContext(), ("samples_" + de::toString(sampleCount)).c_str()));
            for (const auto &sourceCase : sourceCases)
            {
                // Input attachments cannot be used with dynamic rendering.
                if (sourceCase.sampleSource == SAMPLE_SOURCE_SUBPASS_INPUT &&
                    isConstructionTypeShaderObject(m_pipelineConstructionType))
                    continue;

                MovePtr<tcu::TestCaseGroup> sourceGroup(new tcu::TestCaseGroup(getTestContext(), sourceCase.name));
                for (const auto colorFormat : colorFormats)
                {
                    TestParams params;
                    params.pipelineConstructionType = m_pipelineConstructionType;
                    params.renderSize               = UVec2(32, 32);
                    params.colorFormat              = colorFormat;
                    params.numColorSamples          = sampleCount;
                    params.numLayers                = sourceCase.numLayers;
                    params.sampleSource             = sourceCase.sampleSource;

                    std::string testName(de::toLower(getFormatName(colorFormat)).substr(10));
                    sourceGroup->addChild(new FragmentMaskTestCase(getTestContext(), testName, params));
                }
                sampleCountGroup->addChild(sourceGroup.release());
            }
            addChild(sampleCountGroup.release());
        }
    }
}

} // namespace

tcu::TestCaseGroup *createMultisampleShaderFragmentMaskTests(tcu::TestContext &testCtx,
                                                             PipelineConstructionType pipelineConstructionType)
{
    return new ShaderFragmentMaskTestGroup(testCtx, pipelineConstructionType);
}

} // namespace vkt::pipeline
