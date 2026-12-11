/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2023 LunarG, Inc.
 * Copyright (c) 2023 Nintendo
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
 * \brief Shader Object Misc Tests
 *//*--------------------------------------------------------------------*/

#include "vktShaderObjectMiscTests.hpp"
#include "vktShaderObjectNonLastStageBuiltinTests.hpp"
#include "deUniquePtr.hpp"
#include "tcuImageCompare.hpp"
#include "tcuTestCase.hpp"
#include "vktTestCase.hpp"
#include "vkShaderObjectUtil.hpp"
#include "vktShaderObjectCreateUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkImageWithMemory.hpp"
#include "vkTypeUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkBarrierUtil.hpp"
#include "deMath.hpp"
#include "vktCustomInstancesDevices.hpp"
#include "tcuCommandLine.hpp"
#include "tcuTextureUtil.hpp"
#include "vktTestCaseUtil.hpp"
#include "vktTestGroupUtil.hpp"

#include <cstring>
#include <memory>
#include <sstream>

namespace vkt
{
namespace ShaderObject
{

namespace
{

struct TestParams
{
    bool blendEnabled[2];
    bool vertexInputBefore;
    bool vertexBuffersNullStride;
    uint32_t stride;
    bool destroyDescriptorSetLayout;
};

vk::VkFormat findDSFormat(const vk::InstanceInterface &vki, const vk::VkPhysicalDevice physicalDevice)
{
    const vk::VkFormat dsFormats[] = {
        vk::VK_FORMAT_D24_UNORM_S8_UINT,
        vk::VK_FORMAT_D32_SFLOAT_S8_UINT,
        vk::VK_FORMAT_D16_UNORM_S8_UINT,
    };

    for (uint32_t i = 0; i < 3; ++i)
    {
        const vk::VkFormatProperties formatProperties =
            getPhysicalDeviceFormatProperties(vki, physicalDevice, dsFormats[i]);
        if ((formatProperties.optimalTilingFeatures & vk::VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0)
            return dsFormats[i];
    }
    return vk::VK_FORMAT_UNDEFINED;
}

class ShaderObjectMiscInstance : public vkt::TestInstance
{
public:
    ShaderObjectMiscInstance(Context &context, const TestParams &params) : vkt::TestInstance(context), m_params(params)
    {
    }
    virtual ~ShaderObjectMiscInstance(void)
    {
    }

    tcu::TestStatus iterate(void) override;

private:
    void setVertexInput(const vk::DeviceInterface &vk, vk::VkCommandBuffer cmdBuffer, vk::VkDeviceSize stride) const;
    void bindVertexBuffers(const vk::DeviceInterface &vk, vk::VkCommandBuffer cmdBuffer, vk::VkDeviceSize *stride,
                           vk::VkBuffer buffer, vk::VkDeviceSize bufferSize) const;
    TestParams m_params;
};

void ShaderObjectMiscInstance::setVertexInput(const vk::DeviceInterface &vk, vk::VkCommandBuffer cmdBuffer,
                                              vk::VkDeviceSize stride) const
{
    vk::VkVertexInputBindingDescription2EXT bindingDescription     = vk::initVulkanStructure();
    bindingDescription.binding                                     = 0u;
    bindingDescription.stride                                      = (uint32_t)stride;
    bindingDescription.inputRate                                   = vk::VK_VERTEX_INPUT_RATE_VERTEX;
    bindingDescription.divisor                                     = 1u;
    vk::VkVertexInputAttributeDescription2EXT attributeDescription = vk::initVulkanStructure();
    attributeDescription.location                                  = 0u;
    attributeDescription.binding                                   = 0u;
    attributeDescription.format                                    = vk::VK_FORMAT_R32G32B32A32_SFLOAT;
    attributeDescription.offset                                    = 0u;
    vk.cmdSetVertexInputEXT(cmdBuffer, 1u, &bindingDescription, 1u, &attributeDescription);
}

void ShaderObjectMiscInstance::bindVertexBuffers(const vk::DeviceInterface &vk, vk::VkCommandBuffer cmdBuffer,
                                                 vk::VkDeviceSize *stride, vk::VkBuffer buffer,
                                                 vk::VkDeviceSize bufferSize) const
{
    vk::VkDeviceSize offset = 0u;
    vk.cmdBindVertexBuffers2(cmdBuffer, 0u, 1u, &buffer, &offset, &bufferSize, stride);
}

tcu::TestStatus ShaderObjectMiscInstance::iterate(void)
{
    const vk::VkInstance instance = m_context.getInstance();
    const vk::InstanceDriver instanceDriver(m_context.getPlatformInterface(), instance);
    const vk::DeviceInterface &vk   = m_context.getDeviceInterface();
    const vk::VkDevice device       = m_context.getDevice();
    const vk::VkQueue queue         = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    auto &alloc                     = m_context.getDefaultAllocator();
    tcu::TestLog &log               = m_context.getTestContext().getLog();
    const auto deviceExtensions     = vk::removeUnsupportedShaderObjectExtensions(
        m_context.getInstanceInterface(), m_context.getPhysicalDevice(), m_context.getDeviceExtensions());
    const bool tessellationSupported = m_context.getDeviceFeatures().tessellationShader;
    const bool geometrySupported     = m_context.getDeviceFeatures().geometryShader;
    const bool taskSupported         = m_context.getMeshShaderFeaturesEXT().taskShader;
    const bool meshSupported         = m_context.getMeshShaderFeaturesEXT().meshShader;

    vk::VkFormat colorAttachmentFormat = vk::VK_FORMAT_R8G8B8A8_UNORM;
    const auto subresourceRange        = vk::makeImageSubresourceRange(vk::VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const auto subresourceLayers       = vk::makeImageSubresourceLayers(vk::VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const vk::VkRect2D renderArea      = vk::makeRect2D(0, 0, 32, 32);
    vk::VkExtent3D extent              = {renderArea.extent.width, renderArea.extent.height, 1};

    const vk::VkImageCreateInfo createInfo = {
        vk::VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType            sType
        nullptr,                                 // const void*                pNext
        0u,                                      // VkImageCreateFlags        flags
        vk::VK_IMAGE_TYPE_2D,                    // VkImageType                imageType
        colorAttachmentFormat,                   // VkFormat                    format
        {32, 32, 1},                             // VkExtent3D                extent
        1u,                                      // uint32_t                    mipLevels
        1u,                                      // uint32_t                    arrayLayers
        vk::VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits    samples
        vk::VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling            tiling
        vk::VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT, // VkImageUsageFlags        usage
        vk::VK_SHARING_MODE_EXCLUSIVE, // VkSharingMode            sharingMode
        0,                             // uint32_t                    queueFamilyIndexCount
        nullptr,                       // const uint32_t*            pQueueFamilyIndices
        vk::VK_IMAGE_LAYOUT_UNDEFINED  // VkImageLayout            initialLayout
    };

    const uint32_t colorAttachmentCount = 2;

    std::vector<de::MovePtr<vk::ImageWithMemory>> images(colorAttachmentCount);
    std::vector<vk::Move<vk::VkImageView>> imageViews(colorAttachmentCount);
    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        images[i] = de::MovePtr<vk::ImageWithMemory>(
            new vk::ImageWithMemory(vk, device, alloc, createInfo, vk::MemoryRequirement::Any));
        imageViews[i] = vk::makeImageView(vk, device, **images[i], vk::VK_IMAGE_VIEW_TYPE_2D, colorAttachmentFormat,
                                          subresourceRange);
    }

    const vk::VkDeviceSize colorOutputBufferSize =
        renderArea.extent.width * renderArea.extent.height * tcu::getPixelSize(vk::mapVkFormat(colorAttachmentFormat));
    std::vector<de::MovePtr<vk::BufferWithMemory>> colorOutputBuffers(colorAttachmentCount);
    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        colorOutputBuffers[i] = de::MovePtr<vk::BufferWithMemory>(new vk::BufferWithMemory(
            vk, device, alloc, makeBufferCreateInfo(colorOutputBufferSize, vk::VK_BUFFER_USAGE_TRANSFER_DST_BIT),
            vk::MemoryRequirement::HostVisible));
    }

    const vk::Move<vk::VkCommandPool> cmdPool(vk::createCommandPool(vk, device, 0u, queueFamilyIndex));
    const vk::Move<vk::VkCommandBuffer> cmdBuffer(
        vk::allocateCommandBuffer(vk, device, *cmdPool, vk::VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    vk::Move<vk::VkDescriptorSetLayout> descriptorSetLayout(
        vk::DescriptorSetLayoutBuilder()
            .addSingleBinding(vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, vk::VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(vk, device));

    const vk::Unique<vk::VkDescriptorPool> descriptorPool(
        vk::DescriptorPoolBuilder()
            .addType(vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
            .build(vk, device, vk::VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u));

    const vk::VkDeviceSize bufferSizeBytes = sizeof(tcu::Vec4);
    const vk::Unique<vk::VkDescriptorSet> descriptorSet(
        makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayout));
    const vk::BufferWithMemory inputBuffer(
        vk, device, alloc, vk::makeBufferCreateInfo(bufferSizeBytes, vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vk::MemoryRequirement::HostVisible);

    const vk::VkDescriptorBufferInfo descriptorInfo = vk::makeDescriptorBufferInfo(*inputBuffer, 0ull, bufferSizeBytes);
    vk::DescriptorSetUpdateBuilder()
        .writeSingle(*descriptorSet, vk::DescriptorSetUpdateBuilder::Location::binding(0u),
                     vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &descriptorInfo)
        .update(vk, device);
    const auto pipelineLayout = makePipelineLayout(vk, device, *descriptorSetLayout);

    float *inputDataPtr = reinterpret_cast<float *>(inputBuffer.getAllocation().getHostPtr());
    memset(inputDataPtr, 0, bufferSizeBytes);
    for (uint32_t i = 0; i < 4; ++i)
        inputDataPtr[i] = 0.5f;
    flushAlloc(vk, device, inputBuffer.getAllocation());

    const auto &binaries = m_context.getBinaryCollection();
    const auto vertShader =
        vk::createShader(vk, device,
                         vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_VERTEX_BIT, binaries.get("inputVert"),
                                                  tessellationSupported, geometrySupported, &*descriptorSetLayout));
    const auto fragShader =
        vk::createShader(vk, device,
                         vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_FRAGMENT_BIT, binaries.get("multiFrag"),
                                                  tessellationSupported, geometrySupported, &*descriptorSetLayout));

    const vk::VkClearValue clearValue = vk::makeClearValueColor({0.0f, 0.0f, 0.0f, 0.0f});
    vk::beginCommandBuffer(vk, *cmdBuffer);

    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        vk::VkImageMemoryBarrier preImageBarrier = vk::makeImageMemoryBarrier(
            vk::VK_ACCESS_NONE, vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, vk::VK_IMAGE_LAYOUT_UNDEFINED,
            vk::VK_IMAGE_LAYOUT_GENERAL, **images[i], subresourceRange);
        vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                              vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, (vk::VkDependencyFlags)0u, 0u, nullptr,
                              0u, nullptr, 1u, &preImageBarrier);
    }

    std::vector<vk::VkRenderingAttachmentInfoKHR> colorAttachments(colorAttachmentCount);
    vk::VkRenderingAttachmentInfoKHR colorAttachment{
        vk::VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR, // VkStructureType sType;
        nullptr,                                             // const void* pNext;
        VK_NULL_HANDLE,                                      // VkImageView imageView;
        vk::VK_IMAGE_LAYOUT_GENERAL,                         // VkImageLayout imageLayout;
        vk::VK_RESOLVE_MODE_NONE,                            // VkResolveModeFlagBits resolveMode;
        VK_NULL_HANDLE,                                      // VkImageView resolveImageView;
        vk::VK_IMAGE_LAYOUT_UNDEFINED,                       // VkImageLayout resolveImageLayout;
        vk::VK_ATTACHMENT_LOAD_OP_CLEAR,                     // VkAttachmentLoadOp loadOp;
        vk::VK_ATTACHMENT_STORE_OP_STORE,                    // VkAttachmentStoreOp storeOp;
        clearValue                                           // VkClearValue clearValue;
    };

    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        colorAttachment.imageView = *imageViews[i];
        colorAttachments[i]       = colorAttachment;
    }

    vk::VkRenderingInfoKHR renderingInfo{
        vk::VK_STRUCTURE_TYPE_RENDERING_INFO_KHR,
        nullptr,
        (vk::VkRenderingFlags)0u,          // VkRenderingFlagsKHR flags;
        renderArea,                        // VkRect2D renderArea;
        1u,                                // uint32_t layerCount;
        0x0,                               // uint32_t viewMask;
        (uint32_t)colorAttachments.size(), // uint32_t colorAttachmentCount;
        colorAttachments.data(),           // const VkRenderingAttachmentInfoKHR* pColorAttachments;
        nullptr,                           // const VkRenderingAttachmentInfoKHR* pDepthAttachment;
        nullptr,                           // const VkRenderingAttachmentInfoKHR* pStencilAttachment;
    };

    const vk::VkDeviceSize bufferSize        = 1024;
    de::MovePtr<vk::BufferWithMemory> buffer = de::MovePtr<vk::BufferWithMemory>(new vk::BufferWithMemory(
        vk, device, alloc, vk::makeBufferCreateInfo(bufferSize, vk::VK_BUFFER_USAGE_VERTEX_BUFFER_BIT),
        vk::MemoryRequirement::HostVisible));
    float *dataPtr                           = reinterpret_cast<float *>(buffer->getAllocation().getHostPtr());
    memset(dataPtr, 0, bufferSize);
    for (uint32_t i = 0; i < 4; ++i)
    {
        dataPtr[i * (m_params.stride / sizeof(float)) + 0] = float(i & 1);
        dataPtr[i * (m_params.stride / sizeof(float)) + 1] = float((i >> 1) & 1);
        dataPtr[i * (m_params.stride / sizeof(float)) + 2] = 0.0f;
        dataPtr[i * (m_params.stride / sizeof(float)) + 3] = 1.0f;
    }
    flushAlloc(vk, device, buffer->getAllocation());

    vk::Move<vk::VkDescriptorSetLayout> null;
    if (m_params.destroyDescriptorSetLayout)
        descriptorSetLayout = null;

    vk.cmdBeginRendering(*cmdBuffer, &renderingInfo);
    vk::setDefaultShaderObjectDynamicStates(vk, *cmdBuffer, deviceExtensions, vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
                                            false);

    vk::VkColorBlendEquationEXT colorBlendEquation = {
        vk::VK_BLEND_FACTOR_ONE,                 // VkBlendFactor srcColorBlendFactor;
        vk::VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, // VkBlendFactor dstColorBlendFactor;
        vk::VK_BLEND_OP_ADD,                     // VkBlendOp colorBlendOp;
        vk::VK_BLEND_FACTOR_ONE,                 // VkBlendFactor srcAlphaBlendFactor;
        vk::VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, // VkBlendFactor dstAlphaBlendFactor;
        vk::VK_BLEND_OP_ADD,                     // VkBlendOp alphaBlendOp;
    };
    vk::VkColorComponentFlags colorWriteMask = vk::VK_COLOR_COMPONENT_R_BIT | vk::VK_COLOR_COMPONENT_G_BIT |
                                               vk::VK_COLOR_COMPONENT_B_BIT | vk::VK_COLOR_COMPONENT_A_BIT;
    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        vk::VkBool32 colorBlendEnable = m_params.blendEnabled[i] ? VK_TRUE : VK_FALSE;
        vk.cmdSetColorBlendEnableEXT(*cmdBuffer, i, 1u, &colorBlendEnable);
        if (m_params.blendEnabled[i])
        {
            vk.cmdSetColorBlendEquationEXT(*cmdBuffer, i, 1u, &colorBlendEquation);
        }
        vk.cmdSetColorWriteMaskEXT(*cmdBuffer, i, 1u, &colorWriteMask);
    }
    const vk::VkPhysicalDeviceProperties properties =
        vk::getPhysicalDeviceProperties(instanceDriver, m_context.getPhysicalDevice());
    std::vector<vk::VkBool32> colorWriteEnables(properties.limits.maxColorAttachments);
    for (uint32_t i = 0; i < properties.limits.maxColorAttachments; ++i)
    {
        colorWriteEnables[i] = i < colorAttachmentCount ? VK_TRUE : VK_FALSE;
    }
    vk.cmdSetColorWriteEnableEXT(*cmdBuffer, properties.limits.maxColorAttachments, colorWriteEnables.data());

    if (m_params.vertexInputBefore)
        setVertexInput(vk, *cmdBuffer, m_params.vertexBuffersNullStride ? m_params.stride : 100);

    vk::VkDeviceSize stride   = m_params.stride;
    vk::VkDeviceSize *pStride = m_params.vertexBuffersNullStride ? nullptr : &stride;
    bindVertexBuffers(vk, *cmdBuffer, pStride, **buffer, bufferSize);

    if (!m_params.vertexInputBefore)
        setVertexInput(vk, *cmdBuffer, m_params.stride);

    vk.cmdBindDescriptorSets(*cmdBuffer, vk::VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout.get(), 0, 1,
                             &descriptorSet.get(), 0, nullptr);

    vk::bindGraphicsShaders(vk, *cmdBuffer, *vertShader, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, *fragShader,
                            taskSupported, meshSupported);
    vk.cmdDraw(*cmdBuffer, 4, 1, 0, 0);
    vk.cmdDraw(*cmdBuffer, 4, 1, 0, 0);

    vk::endRendering(vk, *cmdBuffer);

    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        vk::VkImageMemoryBarrier postImageBarrier = vk::makeImageMemoryBarrier(
            vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, vk::VK_ACCESS_TRANSFER_READ_BIT, vk::VK_IMAGE_LAYOUT_GENERAL,
            vk::VK_IMAGE_LAYOUT_GENERAL, **images[i], subresourceRange);
        vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                              vk::VK_PIPELINE_STAGE_TRANSFER_BIT, (vk::VkDependencyFlags)0u, 0u, nullptr, 0u, nullptr,
                              1u, &postImageBarrier);
    }

    const vk::VkBufferImageCopy copyRegion = vk::makeBufferImageCopy(extent, subresourceLayers);
    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
        vk.cmdCopyImageToBuffer(*cmdBuffer, **images[i], vk::VK_IMAGE_LAYOUT_GENERAL, **colorOutputBuffers[i], 1u,
                                &copyRegion);

    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        const vk::VkBufferMemoryBarrier copyBufferBarrier = vk::makeBufferMemoryBarrier(
            vk::VK_ACCESS_TRANSFER_WRITE_BIT, vk::VK_ACCESS_HOST_READ_BIT, **colorOutputBuffers[i], 0u, VK_WHOLE_SIZE);
        vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_TRANSFER_BIT, vk::VK_PIPELINE_STAGE_HOST_BIT,
                              (vk::VkDependencyFlags)0u, 0u, nullptr, 1u, &copyBufferBarrier, 0u, nullptr);
    }

    vk::endCommandBuffer(vk, *cmdBuffer);

    vk::submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    const int32_t width        = renderArea.extent.width;
    const int32_t height       = renderArea.extent.height;
    const float threshold      = 1.0f / 256.0f;
    const int32_t xOffset      = width / 8;
    const int32_t yOffset      = height / 8;
    const tcu::Vec4 refColor1  = tcu::Vec4(0.75f, 0.75f, 0.75f, 0.75f);
    const tcu::Vec4 refColor2  = tcu::Vec4(0.5f, 0.5f, 0.5f, 0.5f);
    const tcu::Vec4 blackColor = tcu::Vec4(0.0f, 0.0f, 0.0f, 0.0f);

    for (uint32_t k = 0; k < colorAttachmentCount; ++k)
    {
        invalidateAlloc(vk, device, colorOutputBuffers[k]->getAllocation());

        tcu::ConstPixelBufferAccess resultBuffer = tcu::ConstPixelBufferAccess(
            vk::mapVkFormat(colorAttachmentFormat), renderArea.extent.width, renderArea.extent.height, 1,
            (const void *)colorOutputBuffers[k]->getAllocation().getHostPtr());
        for (int32_t j = 0; j < height; ++j)
        {
            for (int32_t i = 0; i < width; ++i)
            {
                const tcu::Vec4 color = resultBuffer.getPixel(i, j).asFloat();

                tcu::Vec4 expectedColor = blackColor;
                if (i >= xOffset && i < width - xOffset && j >= yOffset && j < height - yOffset)
                {
                    if (m_params.blendEnabled[k])
                        expectedColor = refColor1;
                    else
                        expectedColor = refColor2;
                }

                if (deFloatAbs(color.x() - expectedColor.x()) > threshold ||
                    deFloatAbs(color.y() - expectedColor.y()) > threshold ||
                    deFloatAbs(color.z() - expectedColor.z()) > threshold ||
                    deFloatAbs(color.w() - expectedColor.w()) > threshold)
                {
                    log << tcu::TestLog::Message << "Color at (" << i << ", " << j << ") was " << color
                        << ", but expected color was " << expectedColor << tcu::TestLog::EndMessage;
                    return tcu::TestStatus::fail("Fail");
                }
            }
        }
    }

    return tcu::TestStatus::pass("Pass");
}

class ShaderObjectMiscCase : public vkt::TestCase
{
public:
    ShaderObjectMiscCase(tcu::TestContext &testCtx, const std::string &name, const TestParams &params)
        : vkt::TestCase(testCtx, name)
        , m_params(params)
    {
    }
    virtual ~ShaderObjectMiscCase(void)
    {
    }

    void checkSupport(vkt::Context &context) const override;
    virtual void initPrograms(vk::SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new ShaderObjectMiscInstance(context, m_params);
    }

private:
    TestParams m_params;
};

void ShaderObjectMiscCase::checkSupport(Context &context) const
{
    context.requireDeviceFunctionality("VK_EXT_shader_object");
}

void ShaderObjectMiscCase::initPrograms(vk::SourceCollections &programCollection) const
{
    std::stringstream inputVert;
    std::stringstream multiFrag;

    inputVert << "#version 450\n"
              << "layout(location = 0) in vec4 inPos;\n"
              << "void main() {\n"
              << "    gl_Position = vec4((inPos.xy - 0.5f) * 1.5f, inPos.zw);\n"
              << "}\n";

    multiFrag << "#version 450\n"
              << "layout(set=0, binding=0) readonly buffer inputBuf {\n"
              << "    vec4 color;\n"
              << "};\n"
              << "layout (location=0) out vec4 outColor0;\n"
              << "layout (location=1) out vec4 outColor1;\n"
              << "void main() {\n"
              << "    outColor0 = color;\n"
              << "    outColor1 = color;\n"
              << "}\n";

    programCollection.glslSources.add("inputVert") << glu::VertexSource(inputVert.str());
    programCollection.glslSources.add("multiFrag") << glu::FragmentSource(multiFrag.str());
}

de::MovePtr<tcu::TextureLevel> readDepthAttachment(const vk::DeviceInterface &vk, vk::VkDevice device,
                                                   vk::VkQueue queue, uint32_t queueFamilyIndex,
                                                   vk::Allocator &allocator, vk::VkImage image, vk::VkFormat format,
                                                   const tcu::UVec2 &renderSize, vk::VkImageLayout currentLayout)
{
    vk::Move<vk::VkBuffer> buffer;
    de::MovePtr<vk::Allocation> bufferAlloc;
    vk::Move<vk::VkCommandPool> cmdPool;
    vk::Move<vk::VkCommandBuffer> cmdBuffer;

    tcu::TextureFormat retFormat(tcu::TextureFormat::D, tcu::TextureFormat::CHANNELTYPE_LAST);
    tcu::TextureFormat bufferFormat(tcu::TextureFormat::D, tcu::TextureFormat::CHANNELTYPE_LAST);
    const vk::VkImageAspectFlags barrierAspect =
        vk::VK_IMAGE_ASPECT_DEPTH_BIT |
        (mapVkFormat(format).order == tcu::TextureFormat::DS ? vk::VK_IMAGE_ASPECT_STENCIL_BIT :
                                                               (vk::VkImageAspectFlagBits)0);

    switch (format)
    {
    case vk::VK_FORMAT_D16_UNORM:
    case vk::VK_FORMAT_D16_UNORM_S8_UINT:
        bufferFormat.type = retFormat.type = tcu::TextureFormat::UNORM_INT16;
        break;
    case vk::VK_FORMAT_D24_UNORM_S8_UINT:
    case vk::VK_FORMAT_X8_D24_UNORM_PACK32:
        retFormat.type = tcu::TextureFormat::UNORM_INT24;
        // vkCmdCopyBufferToImage copies D24 data to 32-bit pixels.
        bufferFormat.type = tcu::TextureFormat::UNSIGNED_INT_24_8_REV;
        break;
    case vk::VK_FORMAT_D32_SFLOAT:
    case vk::VK_FORMAT_D32_SFLOAT_S8_UINT:
        bufferFormat.type = retFormat.type = tcu::TextureFormat::FLOAT;
        break;
    default:
        TCU_FAIL("unrecognized format");
    }

    const vk::VkDeviceSize pixelDataSize = renderSize.x() * renderSize.y() * bufferFormat.getPixelSize();
    de::MovePtr<tcu::TextureLevel> resultLevel(new tcu::TextureLevel(retFormat, renderSize.x(), renderSize.y()));

    // Create destination buffer
    {
        const vk::VkBufferCreateInfo bufferParams = {
            vk::VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // VkStructureType sType;
            nullptr,                                  // const void* pNext;
            0u,                                       // VkBufferCreateFlags flags;
            pixelDataSize,                            // VkDeviceSize size;
            vk::VK_BUFFER_USAGE_TRANSFER_DST_BIT,     // VkBufferUsageFlags usage;
            vk::VK_SHARING_MODE_EXCLUSIVE,            // VkSharingMode sharingMode;
            0u,                                       // uint32_t queueFamilyIndexCount;
            nullptr                                   // const uint32_t* pQueueFamilyIndices;
        };

        buffer = createBuffer(vk, device, &bufferParams);
        bufferAlloc =
            allocator.allocate(getBufferMemoryRequirements(vk, device, *buffer), vk::MemoryRequirement::HostVisible);
        VK_CHECK(vk.bindBufferMemory(device, *buffer, bufferAlloc->getMemory(), bufferAlloc->getOffset()));
    }

    // Create command pool and buffer
    cmdPool   = createCommandPool(vk, device, vk::VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queueFamilyIndex);
    cmdBuffer = allocateCommandBuffer(vk, device, *cmdPool, vk::VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vk, *cmdBuffer);
    copyImageToBuffer(vk, *cmdBuffer, image, *buffer, tcu::IVec2(renderSize.x(), renderSize.y()),
                      vk::VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, currentLayout, 1u, barrierAspect,
                      vk::VK_IMAGE_ASPECT_DEPTH_BIT);
    endCommandBuffer(vk, *cmdBuffer);

    submitCommandsAndWait(vk, device, queue, cmdBuffer.get());

    // Read buffer data
    invalidateAlloc(vk, device, *bufferAlloc);
    tcu::copy(*resultLevel,
              tcu::ConstPixelBufferAccess(bufferFormat, resultLevel->getSize(), bufferAlloc->getHostPtr()));

    return resultLevel;
}

de::MovePtr<tcu::TextureLevel> readStencilAttachment(const vk::DeviceInterface &vk, vk::VkDevice device,
                                                     vk::VkQueue queue, uint32_t queueFamilyIndex,
                                                     vk::Allocator &allocator, vk::VkImage image, vk::VkFormat format,
                                                     const tcu::UVec2 &renderSize, vk::VkImageLayout currentLayout)
{
    vk::Move<vk::VkBuffer> buffer;
    de::MovePtr<vk::Allocation> bufferAlloc;
    vk::Move<vk::VkCommandPool> cmdPool;
    vk::Move<vk::VkCommandBuffer> cmdBuffer;

    tcu::TextureFormat retFormat(tcu::TextureFormat::S, tcu::TextureFormat::UNSIGNED_INT8);
    tcu::TextureFormat bufferFormat(tcu::TextureFormat::S, tcu::TextureFormat::UNSIGNED_INT8);

    const vk::VkImageAspectFlags barrierAspect =
        vk::VK_IMAGE_ASPECT_STENCIL_BIT |
        (mapVkFormat(format).order == tcu::TextureFormat::DS ? vk::VK_IMAGE_ASPECT_DEPTH_BIT :
                                                               (vk::VkImageAspectFlagBits)0);
    const vk::VkDeviceSize pixelDataSize = renderSize.x() * renderSize.y() * bufferFormat.getPixelSize();
    de::MovePtr<tcu::TextureLevel> resultLevel(new tcu::TextureLevel(retFormat, renderSize.x(), renderSize.y()));

    // Create destination buffer
    {
        const vk::VkBufferCreateInfo bufferParams = {
            vk::VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // VkStructureType sType;
            nullptr,                                  // const void* pNext;
            0u,                                       // VkBufferCreateFlags flags;
            pixelDataSize,                            // VkDeviceSize size;
            vk::VK_BUFFER_USAGE_TRANSFER_DST_BIT,     // VkBufferUsageFlags usage;
            vk::VK_SHARING_MODE_EXCLUSIVE,            // VkSharingMode sharingMode;
            0u,                                       // uint32_t queueFamilyIndexCount;
            nullptr                                   // const uint32_t* pQueueFamilyIndices;
        };

        buffer = createBuffer(vk, device, &bufferParams);
        bufferAlloc =
            allocator.allocate(getBufferMemoryRequirements(vk, device, *buffer), vk::MemoryRequirement::HostVisible);
        VK_CHECK(vk.bindBufferMemory(device, *buffer, bufferAlloc->getMemory(), bufferAlloc->getOffset()));
    }

    // Create command pool and buffer
    cmdPool   = createCommandPool(vk, device, vk::VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queueFamilyIndex);
    cmdBuffer = allocateCommandBuffer(vk, device, *cmdPool, vk::VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vk, *cmdBuffer);
    copyImageToBuffer(vk, *cmdBuffer, image, *buffer, tcu::IVec2(renderSize.x(), renderSize.y()),
                      vk::VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, currentLayout, 1u, barrierAspect,
                      vk::VK_IMAGE_ASPECT_STENCIL_BIT);
    endCommandBuffer(vk, *cmdBuffer);

    submitCommandsAndWait(vk, device, queue, cmdBuffer.get());

    // Read buffer data
    invalidateAlloc(vk, device, *bufferAlloc);
    tcu::copy(*resultLevel,
              tcu::ConstPixelBufferAccess(bufferFormat, resultLevel->getSize(), bufferAlloc->getHostPtr()));

    return resultLevel;
}

struct StateTestParams
{
    bool pipeline;
    bool meshShader;
    bool vertShader;
    bool tessShader;
    bool geomShader;
    bool fragShader;
    bool logicOp;
    bool alphaToOne;
    bool depthBounds;
    bool depthClamp;
    bool depthClip;
    bool depthClipControl;
    bool colorWrite;
    bool geometryStreams;
    bool discardRectangles;
    bool conservativeRasterization;
    bool rasterizerDiscardEnable;
    bool lines;
    bool sampleLocations;
    bool provokingVertex;
    bool lineRasterization;
    vk::VkCullModeFlagBits cullMode;
    bool stencilTestEnable;
    bool depthTestEnable;
    bool depthWriteEnable;
    bool depthBiasEnable;
    bool depthBoundsTestEnable;
    bool logicOpEnable;
    bool colorBlendEnable;
    bool discardRectanglesEnable;
    bool sampleLocationsEnable;
    bool conservativeRasterizationOverestimate;
    bool stippledLineEnable;
    bool colorWriteEnable;

    void reset()
    {
        logicOp                               = false;
        alphaToOne                            = false;
        depthBounds                           = false;
        depthClamp                            = false;
        depthClip                             = false;
        depthClipControl                      = false;
        colorWrite                            = true;
        geometryStreams                       = false;
        discardRectangles                     = false;
        conservativeRasterization             = false;
        rasterizerDiscardEnable               = false;
        lines                                 = false;
        sampleLocations                       = false;
        provokingVertex                       = false;
        lineRasterization                     = false;
        cullMode                              = vk::VK_CULL_MODE_NONE;
        stencilTestEnable                     = false;
        depthTestEnable                       = false;
        depthWriteEnable                      = false;
        depthBiasEnable                       = false;
        depthBoundsTestEnable                 = false;
        logicOpEnable                         = false;
        colorBlendEnable                      = false;
        discardRectanglesEnable               = false;
        sampleLocationsEnable                 = false;
        conservativeRasterizationOverestimate = false;
        stippledLineEnable                    = false;
        colorWriteEnable                      = true;
    }
};

class ShaderObjectStateInstance : public vkt::TestInstance
{
public:
    ShaderObjectStateInstance(Context &context, const StateTestParams &testParams)
        : vkt::TestInstance(context)
        , m_params(testParams)
        , m_instance(context)
    {
    }
    virtual ~ShaderObjectStateInstance(void)
    {
    }

    tcu::TestStatus iterate(void) override;

private:
    void createDevice(void);
    std::vector<vk::VkDynamicState> getDynamicStates(void) const;
    bool hasDynamicState(const std::vector<vk::VkDynamicState> dynamicStates, const vk::VkDynamicState dynamicState);
    void setDynamicStates(const vk::DeviceInterface &vk, vk::VkCommandBuffer cmdBuffer);
    bool isInsidePrimitive(uint32_t i, uint32_t j, uint32_t width, uint32_t height);

    const StateTestParams m_params;
    const InstanceWrapper m_instance;
    DeviceWrapper m_logicalDevice;
    vk::VkQueue m_logicalDeviceQueue;
};

void ShaderObjectStateInstance::createDevice(void)
{
    vk::VkPhysicalDeviceMeshShaderFeaturesEXT meshShaderFeatuers               = vk::initVulkanStructure();
    vk::VkPhysicalDeviceColorWriteEnableFeaturesEXT colorWriteEnableFeatures   = vk::initVulkanStructure();
    vk::VkPhysicalDeviceDepthClipControlFeaturesEXT depthClipControlFeatures   = vk::initVulkanStructure();
    vk::VkPhysicalDeviceDepthClipEnableFeaturesEXT depthClipEnableFeatures     = vk::initVulkanStructure();
    vk::VkPhysicalDeviceTransformFeedbackFeaturesEXT transformFeedbackFeatures = vk::initVulkanStructure();
    vk::VkPhysicalDeviceLineRasterizationFeatures lineRasterizationFeatures    = vk::initVulkanStructure();

    vk::VkPhysicalDeviceDynamicRenderingFeatures dynamicRenderingFeatures = m_context.getDynamicRenderingFeatures();
    vk::VkPhysicalDeviceShaderObjectFeaturesEXT shaderObjectFeatures      = m_context.getShaderObjectFeaturesEXT();

    vk::VkPhysicalDeviceExtendedDynamicStateFeaturesEXT edsFeatures   = m_context.getExtendedDynamicStateFeaturesEXT();
    vk::VkPhysicalDeviceExtendedDynamicState2FeaturesEXT eds2Features = m_context.getExtendedDynamicState2FeaturesEXT();
    vk::VkPhysicalDeviceExtendedDynamicState3FeaturesEXT eds3Features = m_context.getExtendedDynamicState3FeaturesEXT();
    vk::VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT viFeatures =
        m_context.getVertexInputDynamicStateFeaturesEXT();

    dynamicRenderingFeatures.pNext = nullptr;
    shaderObjectFeatures.pNext     = nullptr;
    edsFeatures.pNext              = nullptr;
    eds2Features.pNext             = nullptr;
    eds3Features.pNext             = nullptr;
    viFeatures.pNext               = nullptr;

    vk::VkPhysicalDeviceFeatures2 features2           = vk::initVulkanStructure();
    features2.features.vertexPipelineStoresAndAtomics = VK_TRUE;
    void *pNext                                       = &dynamicRenderingFeatures;

    const float queuePriority                  = 1.0f;
    std::vector<const char *> deviceExtensions = {"VK_KHR_dynamic_rendering"};
    if (m_params.pipeline)
    {
        const auto &deviceExts = m_context.getDeviceExtensions();
        if (std::find(deviceExts.begin(), deviceExts.end(), "VK_EXT_extended_dynamic_state") != deviceExts.end())
        {
            deviceExtensions.push_back("VK_EXT_extended_dynamic_state");
            edsFeatures.pNext = pNext;
            pNext             = &edsFeatures;
        }
        if (std::find(deviceExts.begin(), deviceExts.end(), "VK_EXT_extended_dynamic_state2") != deviceExts.end())
        {
            deviceExtensions.push_back("VK_EXT_extended_dynamic_state2");
            eds2Features.pNext = pNext;
            pNext              = &eds2Features;
        }
        if (std::find(deviceExts.begin(), deviceExts.end(), "VK_EXT_extended_dynamic_state3") != deviceExts.end())
        {
            deviceExtensions.push_back("VK_EXT_extended_dynamic_state3");
            eds3Features.pNext = pNext;
            pNext              = &eds3Features;
        }
        if (std::find(deviceExts.begin(), deviceExts.end(), "VK_EXT_vertex_input_dynamic_state") != deviceExts.end())
        {
            deviceExtensions.push_back("VK_EXT_vertex_input_dynamic_state");
            viFeatures.pNext = pNext;
            pNext            = &viFeatures;
        }
    }
    else
    {
        deviceExtensions.push_back("VK_EXT_shader_object");
        dynamicRenderingFeatures.pNext = &shaderObjectFeatures;
    }

    if (m_params.tessShader)
        features2.features.tessellationShader = VK_TRUE;
    if (m_params.geomShader)
        features2.features.geometryShader = VK_TRUE;

    if (m_params.logicOp)
        features2.features.logicOp = VK_TRUE;
    if (m_params.alphaToOne)
        features2.features.alphaToOne = VK_TRUE;
    if (m_params.depthBounds)
        features2.features.depthBounds = VK_TRUE;
    if (m_params.depthClamp)
        features2.features.depthClamp = VK_TRUE;
    if (m_params.depthBiasEnable)
        features2.features.depthBiasClamp = VK_TRUE;
    if (m_params.depthClip)
    {
        depthClipEnableFeatures.pNext           = pNext;
        pNext                                   = &depthClipEnableFeatures;
        depthClipEnableFeatures.depthClipEnable = VK_TRUE;
        deviceExtensions.push_back("VK_EXT_depth_clip_enable");
    }
    if (m_params.depthClipControl)
    {
        depthClipControlFeatures.pNext            = pNext;
        pNext                                     = &depthClipControlFeatures;
        depthClipControlFeatures.depthClipControl = VK_TRUE;
        deviceExtensions.push_back("VK_EXT_depth_clip_control");
    }
    if (m_params.colorWrite)
    {
        colorWriteEnableFeatures.pNext            = pNext;
        pNext                                     = &colorWriteEnableFeatures;
        colorWriteEnableFeatures.colorWriteEnable = VK_TRUE;
        deviceExtensions.push_back("VK_EXT_color_write_enable");
    }
    if (m_params.geometryStreams)
    {
        transformFeedbackFeatures.pNext             = pNext;
        pNext                                       = &transformFeedbackFeatures;
        transformFeedbackFeatures.transformFeedback = VK_TRUE;
        transformFeedbackFeatures.geometryStreams   = VK_TRUE;
        deviceExtensions.push_back("VK_EXT_transform_feedback");
    }
    if (m_params.sampleLocations)
        deviceExtensions.push_back("VK_EXT_sample_locations");
    if (m_params.discardRectangles)
        deviceExtensions.push_back("VK_EXT_discard_rectangles");
    if (m_params.conservativeRasterization)
        deviceExtensions.push_back("VK_EXT_conservative_rasterization");
    if (m_params.sampleLocations)
        deviceExtensions.push_back("VK_EXT_sample_locations");
    if (m_params.provokingVertex)
        deviceExtensions.push_back("VK_EXT_provoking_vertex");
    if (m_params.lineRasterization)
    {
        lineRasterizationFeatures.pNext            = pNext;
        pNext                                      = &lineRasterizationFeatures;
        lineRasterizationFeatures.rectangularLines = VK_TRUE;
        const auto &deviceExts                     = m_context.getDeviceExtensions();
        if (std::find(deviceExts.begin(), deviceExts.end(), "VK_KHR_line_rasterization") != deviceExts.end())
        {
            deviceExtensions.push_back("VK_KHR_line_rasterization");
        }
        else
        {
            deviceExtensions.push_back("VK_EXT_line_rasterization");
        }
    }
    if (m_params.meshShader)
    {
        meshShaderFeatuers.pNext      = pNext;
        pNext                         = &meshShaderFeatuers;
        meshShaderFeatuers.meshShader = VK_TRUE;
        deviceExtensions.push_back("VK_EXT_mesh_shader");
    }

    features2.pNext = pNext;

    vk::VkDeviceQueueCreateInfo queueInfo = {
        vk::VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                        // const void* pNext;
        0u,                                             // VkDeviceQueueCreateFlags flags;
        0u,                                             // uint32_t queueFamilyIndex;
        1u,                                             // uint32_t queueCount;
        &queuePriority                                  // const float* pQueuePriorities;
    };

    const vk::VkDeviceCreateInfo deviceInfo = {
        vk::VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, // VkStructureType sType;
        &features2,                               // const void* pNext;
        (vk::VkDeviceCreateFlags)0,               // VkDeviceCreateFlags flags;
        1u,                                       // uint32_t queueCreateInfoCount;
        &queueInfo,                               // const VkDeviceQueueCreateInfo* pQueueCreateInfos;
        0u,                                       // uint32_t enabledLayerCount;
        nullptr,                                  // const char* const* ppEnabledLayerNames;
        uint32_t(deviceExtensions.size()),        // uint32_t enabledExtensionCount;
        deviceExtensions.data(),                  // const char* const* ppEnabledExtensionNames;
        nullptr                                   // const VkPhysicalDeviceFeatures* pEnabledFeatures;
    };

    m_logicalDevice = m_instance.createCustomDevice(&deviceInfo);
    m_logicalDevice.getDriver().getDeviceQueue(m_logicalDevice, m_context.getUniversalQueueFamilyIndex(), 0,
                                               &m_logicalDeviceQueue);
}

std::vector<vk::VkDynamicState> ShaderObjectStateInstance::getDynamicStates(void) const
{
    const auto &edsFeatures  = m_context.getExtendedDynamicStateFeaturesEXT();
    const auto &eds2Features = m_context.getExtendedDynamicState2FeaturesEXT();
    const auto &eds3Features = m_context.getExtendedDynamicState3FeaturesEXT();
    const auto &viFeatures   = m_context.getVertexInputDynamicStateFeaturesEXT();

    std::vector<vk::VkDynamicState> dynamicStates;

    if (edsFeatures.extendedDynamicState)
    {
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT);
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT);
    }

    dynamicStates.push_back(vk::VK_DYNAMIC_STATE_LINE_WIDTH);
    dynamicStates.push_back(vk::VK_DYNAMIC_STATE_DEPTH_BIAS);
    dynamicStates.push_back(vk::VK_DYNAMIC_STATE_BLEND_CONSTANTS);
    dynamicStates.push_back(vk::VK_DYNAMIC_STATE_DEPTH_BOUNDS);
    dynamicStates.push_back(vk::VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK);
    dynamicStates.push_back(vk::VK_DYNAMIC_STATE_STENCIL_WRITE_MASK);
    dynamicStates.push_back(vk::VK_DYNAMIC_STATE_STENCIL_REFERENCE);
    if (edsFeatures.extendedDynamicState && !m_params.meshShader && !m_params.pipeline)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE);
    if (edsFeatures.extendedDynamicState)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_CULL_MODE);
    if (edsFeatures.extendedDynamicState)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_DEPTH_BOUNDS_TEST_ENABLE);
    if (edsFeatures.extendedDynamicState)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_DEPTH_COMPARE_OP);
    if (edsFeatures.extendedDynamicState)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE);
    if (edsFeatures.extendedDynamicState)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE);
    if (edsFeatures.extendedDynamicState)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_FRONT_FACE);
    if (edsFeatures.extendedDynamicState && !m_params.meshShader)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY);
    if (edsFeatures.extendedDynamicState)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_STENCIL_OP);
    if (edsFeatures.extendedDynamicState)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE);
    if (eds2Features.extendedDynamicState2)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE);
    if (eds2Features.extendedDynamicState2 && !m_params.meshShader)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE);
    if (eds2Features.extendedDynamicState2)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE_EXT);
    if (viFeatures.vertexInputDynamicState && !m_params.meshShader && !m_params.pipeline)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_VERTEX_INPUT_EXT);
    if (eds2Features.extendedDynamicState2LogicOp)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_LOGIC_OP_EXT);
    if (eds2Features.extendedDynamicState2PatchControlPoints && !m_params.meshShader)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_PATCH_CONTROL_POINTS_EXT);
    if (eds3Features.extendedDynamicState3TessellationDomainOrigin)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_TESSELLATION_DOMAIN_ORIGIN_EXT);
    if (eds3Features.extendedDynamicState3DepthClampEnable)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_DEPTH_CLAMP_ENABLE_EXT);
    if (eds3Features.extendedDynamicState3PolygonMode)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_POLYGON_MODE_EXT);
    if (eds3Features.extendedDynamicState3RasterizationSamples)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_RASTERIZATION_SAMPLES_EXT);
    if (eds3Features.extendedDynamicState3SampleMask)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_SAMPLE_MASK_EXT);
    if (eds3Features.extendedDynamicState3AlphaToCoverageEnable)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_ALPHA_TO_COVERAGE_ENABLE_EXT);
    if (eds3Features.extendedDynamicState3AlphaToOneEnable)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_ALPHA_TO_ONE_ENABLE_EXT);
    // VUID-vkCmdDraw-None-10862
    if (eds3Features.extendedDynamicState3LogicOpEnable && m_params.fragShader)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_LOGIC_OP_ENABLE_EXT);
    if (eds3Features.extendedDynamicState3ColorBlendEnable && m_params.fragShader)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT);
    if (eds3Features.extendedDynamicState3ColorBlendEquation && m_params.fragShader)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT);
    if (eds3Features.extendedDynamicState3ColorWriteMask && m_params.fragShader)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT);
    if (eds3Features.extendedDynamicState3RasterizationStream)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_RASTERIZATION_STREAM_EXT);
    if (m_params.discardRectangles)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_DISCARD_RECTANGLE_ENABLE_EXT);
    if (m_params.discardRectangles)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_DISCARD_RECTANGLE_MODE_EXT);
    if (m_params.discardRectangles)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_DISCARD_RECTANGLE_EXT);
    if (eds3Features.extendedDynamicState3ConservativeRasterizationMode && m_params.conservativeRasterization)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_CONSERVATIVE_RASTERIZATION_MODE_EXT);
    if (eds3Features.extendedDynamicState3ExtraPrimitiveOverestimationSize && m_params.conservativeRasterization)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_EXTRA_PRIMITIVE_OVERESTIMATION_SIZE_EXT);
    if (eds3Features.extendedDynamicState3DepthClipEnable && m_params.depthClip)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_DEPTH_CLIP_ENABLE_EXT);
    if (eds3Features.extendedDynamicState3SampleLocationsEnable && m_params.sampleLocations)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_SAMPLE_LOCATIONS_ENABLE_EXT);
    if (m_params.sampleLocations)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_SAMPLE_LOCATIONS_EXT);
    if (eds3Features.extendedDynamicState3ProvokingVertexMode && m_params.provokingVertex)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_PROVOKING_VERTEX_MODE_EXT);
    if (eds3Features.extendedDynamicState3LineRasterizationMode && m_params.lineRasterization)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_LINE_RASTERIZATION_MODE_EXT);
    if (eds3Features.extendedDynamicState3LineStippleEnable && m_params.lineRasterization)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_LINE_STIPPLE_ENABLE_EXT);
    if (m_params.lineRasterization)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_LINE_STIPPLE_EXT);
    if (eds3Features.extendedDynamicState3DepthClipNegativeOneToOne && m_params.depthClipControl)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_DEPTH_CLIP_NEGATIVE_ONE_TO_ONE_EXT);
    if (m_params.colorWrite)
        dynamicStates.push_back(vk::VK_DYNAMIC_STATE_COLOR_WRITE_ENABLE_EXT);
    return dynamicStates;
}

bool ShaderObjectStateInstance::hasDynamicState(const std::vector<vk::VkDynamicState> dynamicStates,
                                                const vk::VkDynamicState dynamicState)
{
    if (!m_params.pipeline)
        return true;
    return std::find(dynamicStates.begin(), dynamicStates.end(), dynamicState) != dynamicStates.end();
}

bool extensionEnabled(const std::vector<std::string> &deviceExtensions, const std::string &ext)
{
    return std::find(deviceExtensions.begin(), deviceExtensions.end(), ext) != deviceExtensions.end();
}

void ShaderObjectStateInstance::setDynamicStates(const vk::DeviceInterface &vk, vk::VkCommandBuffer cmdBuffer)
{
    const auto dynamicStates    = getDynamicStates();
    const auto deviceExtensions = vk::removeUnsupportedShaderObjectExtensions(
        m_context.getInstanceInterface(), m_context.getPhysicalDevice(), m_context.getDeviceExtensions());

    vk::VkViewport viewport = {
        0, 0, 32, 32, 0.0f, 1.0f,
    };
    if (m_params.depthClamp)
        viewport.maxDepth = 0.5f;
    if (hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT))
        vk.cmdSetViewportWithCount(cmdBuffer, 1u, &viewport);
    vk::VkRect2D scissor = {{0, 0}, {32, 32}};
    if (hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT))
        vk.cmdSetScissorWithCount(cmdBuffer, 1u, &scissor);
    if (!m_params.rasterizerDiscardEnable && m_params.lines &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_LINE_WIDTH))
        vk.cmdSetLineWidth(cmdBuffer, 1.0f);
    if ((!m_params.rasterizerDiscardEnable && m_params.depthBiasEnable) &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_DEPTH_BIAS))
        vk.cmdSetDepthBias(cmdBuffer, 4.0f, 1.0f, 4.0f);
    else if (hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_DEPTH_BIAS))
        vk.cmdSetDepthBias(cmdBuffer, 1.0f, 0.0f, 1.0f);
    float blendConstants[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    if (m_params.fragShader && !m_params.rasterizerDiscardEnable && m_params.colorBlendEnable &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_BLEND_CONSTANTS))
        vk.cmdSetBlendConstants(cmdBuffer, blendConstants);
    if (!m_params.rasterizerDiscardEnable && m_params.depthBoundsTestEnable &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_DEPTH_BOUNDS))
        vk.cmdSetDepthBounds(cmdBuffer, 0.2f, 0.3f);
    if (hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK))
        vk.cmdSetStencilCompareMask(cmdBuffer, vk::VK_STENCIL_FACE_FRONT_AND_BACK, 0xFFFFFFFF);
    if (hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_STENCIL_WRITE_MASK))
        vk.cmdSetStencilWriteMask(cmdBuffer, vk::VK_STENCIL_FACE_FRONT_AND_BACK, 0xFFFFFFFF);
    if (hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_STENCIL_REFERENCE))
        vk.cmdSetStencilReference(cmdBuffer, vk::VK_STENCIL_FACE_FRONT_AND_BACK, 0xFFFFFFFF);
    if (hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE))
        vk.cmdBindVertexBuffers2(cmdBuffer, 0, 0, nullptr, nullptr, nullptr, nullptr);
    if (!m_params.rasterizerDiscardEnable && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_CULL_MODE))
        vk.cmdSetCullMode(cmdBuffer, m_params.cullMode);
    if (!m_params.rasterizerDiscardEnable && m_params.depthBounds &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_DEPTH_BOUNDS_TEST_ENABLE))
        vk.cmdSetDepthBoundsTestEnable(cmdBuffer, m_params.depthBoundsTestEnable ? VK_TRUE : VK_FALSE);
    if (!m_params.rasterizerDiscardEnable && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_DEPTH_COMPARE_OP))
        vk.cmdSetDepthCompareOp(cmdBuffer, vk::VK_COMPARE_OP_LESS);
    if (!m_params.rasterizerDiscardEnable && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE))
        vk.cmdSetDepthTestEnable(cmdBuffer, m_params.depthTestEnable ? VK_TRUE : VK_FALSE);
    if (!m_params.rasterizerDiscardEnable && (m_params.depthTestEnable || m_params.depthWriteEnable) &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE))
        vk.cmdSetDepthWriteEnable(cmdBuffer, m_params.depthWriteEnable);
    if (!m_params.rasterizerDiscardEnable && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_FRONT_FACE))
        vk.cmdSetFrontFace(cmdBuffer, vk::VK_FRONT_FACE_CLOCKWISE);
    if (m_params.vertShader && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY))
    {
        if (m_params.tessShader)
            vk.cmdSetPrimitiveTopology(cmdBuffer, vk::VK_PRIMITIVE_TOPOLOGY_PATCH_LIST);
        else if (m_params.lines)
            vk.cmdSetPrimitiveTopology(cmdBuffer, vk::VK_PRIMITIVE_TOPOLOGY_LINE_LIST);
        else
            vk.cmdSetPrimitiveTopology(cmdBuffer, vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
    }
    if (!m_params.rasterizerDiscardEnable && m_params.stencilTestEnable &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_STENCIL_OP))
        vk.cmdSetStencilOp(cmdBuffer, vk::VK_STENCIL_FACE_FRONT_AND_BACK, vk::VK_STENCIL_OP_REPLACE,
                           vk::VK_STENCIL_OP_REPLACE, vk::VK_STENCIL_OP_REPLACE, vk::VK_COMPARE_OP_GREATER);
    if (!m_params.rasterizerDiscardEnable && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE))
        vk.cmdSetStencilTestEnable(cmdBuffer, m_params.stencilTestEnable ? VK_TRUE : VK_FALSE);
    if (!m_params.rasterizerDiscardEnable && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE))
        vk.cmdSetDepthBiasEnable(cmdBuffer, m_params.depthBiasEnable ? VK_TRUE : VK_FALSE);
    if (m_params.vertShader && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE))
        vk.cmdSetPrimitiveRestartEnable(cmdBuffer, VK_FALSE);
    if (hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE))
        vk.cmdSetRasterizerDiscardEnable(cmdBuffer, m_params.rasterizerDiscardEnable ? VK_TRUE : VK_FALSE);
    if (m_params.vertShader && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE))
        if (extensionEnabled(deviceExtensions, "VK_EXT_shader_object") ||
            extensionEnabled(deviceExtensions, "VK_EXT_vertex_input_dynamic_state"))
            vk.cmdSetVertexInputEXT(cmdBuffer, 0u, nullptr, 0u, nullptr);
    if (m_params.fragShader && !m_params.rasterizerDiscardEnable && m_params.logicOpEnable &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_LOGIC_OP_EXT))
        vk.cmdSetLogicOpEXT(cmdBuffer, vk::VK_LOGIC_OP_COPY);
    if (hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_PATCH_CONTROL_POINTS_EXT))
        vk.cmdSetPatchControlPointsEXT(cmdBuffer, 4u);
    if (m_params.tessShader && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_TESSELLATION_DOMAIN_ORIGIN_EXT))
        vk.cmdSetTessellationDomainOriginEXT(cmdBuffer, vk::VK_TESSELLATION_DOMAIN_ORIGIN_UPPER_LEFT);
    if (!m_params.rasterizerDiscardEnable && m_params.depthClamp)
        vk.cmdSetDepthClampEnableEXT(cmdBuffer, VK_TRUE);
    else if (hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_DEPTH_CLAMP_ENABLE_EXT))
        vk.cmdSetDepthClampEnableEXT(cmdBuffer, m_params.depthClamp ? VK_TRUE : VK_FALSE);
    if (!m_params.rasterizerDiscardEnable && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_POLYGON_MODE_EXT))
        vk.cmdSetPolygonModeEXT(cmdBuffer, vk::VK_POLYGON_MODE_FILL);
    if (!m_params.rasterizerDiscardEnable &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_RASTERIZATION_SAMPLES_EXT))
        vk.cmdSetRasterizationSamplesEXT(cmdBuffer, vk::VK_SAMPLE_COUNT_1_BIT);
    vk::VkSampleMask sampleMask = 0xFFFFFFFF;
    if (!m_params.rasterizerDiscardEnable && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_SAMPLE_MASK_EXT))
        vk.cmdSetSampleMaskEXT(cmdBuffer, vk::VK_SAMPLE_COUNT_1_BIT, &sampleMask);
    if (!m_params.rasterizerDiscardEnable &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_ALPHA_TO_COVERAGE_ENABLE_EXT))
        vk.cmdSetAlphaToCoverageEnableEXT(cmdBuffer, VK_FALSE);
    if (!m_params.rasterizerDiscardEnable && m_params.alphaToOne)
        vk.cmdSetAlphaToOneEnableEXT(cmdBuffer, VK_TRUE);
    else if (hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_ALPHA_TO_ONE_ENABLE_EXT))
        vk.cmdSetAlphaToOneEnableEXT(cmdBuffer, m_params.alphaToOne ? VK_TRUE : VK_FALSE);
    if (m_params.fragShader && !m_params.rasterizerDiscardEnable && m_params.logicOp &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_LOGIC_OP_ENABLE_EXT))
        vk.cmdSetLogicOpEnableEXT(cmdBuffer, m_params.logicOpEnable ? VK_TRUE : VK_FALSE);
    vk::VkBool32 colorBlendEnable = m_params.colorBlendEnable ? VK_TRUE : VK_FALSE;
    if (m_params.fragShader && !m_params.rasterizerDiscardEnable &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT))
        vk.cmdSetColorBlendEnableEXT(cmdBuffer, 0u, 1u, &colorBlendEnable);
    vk::VkColorBlendEquationEXT colorBlendEquation = {
        vk::VK_BLEND_FACTOR_ONE, // VkBlendFactor srcColorBlendFactor;
        vk::VK_BLEND_FACTOR_ONE, // VkBlendFactor dstColorBlendFactor;
        vk::VK_BLEND_OP_ADD,     // VkBlendOp colorBlendOp;
        vk::VK_BLEND_FACTOR_ONE, // VkBlendFactor srcAlphaBlendFactor;
        vk::VK_BLEND_FACTOR_ONE, // VkBlendFactor dstAlphaBlendFactor;
        vk::VK_BLEND_OP_ADD,     // VkBlendOp alphaBlendOp;
    };
    if (m_params.fragShader && !m_params.rasterizerDiscardEnable &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT))
        vk.cmdSetColorBlendEquationEXT(cmdBuffer, 0u, 1u, &colorBlendEquation);
    vk::VkColorComponentFlags colorWriteMask = vk::VK_COLOR_COMPONENT_R_BIT | vk::VK_COLOR_COMPONENT_G_BIT |
                                               vk::VK_COLOR_COMPONENT_B_BIT | vk::VK_COLOR_COMPONENT_A_BIT;
    if (m_params.fragShader && !m_params.rasterizerDiscardEnable &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT))
        vk.cmdSetColorWriteMaskEXT(cmdBuffer, 0u, 1u, &colorWriteMask);
    if (m_params.geomShader && m_params.geometryStreams &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_RASTERIZATION_STREAM_EXT))
        vk.cmdSetRasterizationStreamEXT(cmdBuffer, 0u);
    if (m_params.discardRectangles)
        vk.cmdSetDiscardRectangleEnableEXT(cmdBuffer, m_params.discardRectanglesEnable ? VK_TRUE : VK_FALSE);
    if (m_params.discardRectanglesEnable &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_DISCARD_RECTANGLE_MODE_EXT))
        vk.cmdSetDiscardRectangleModeEXT(cmdBuffer, vk::VK_DISCARD_RECTANGLE_MODE_EXCLUSIVE_EXT);
    if (m_params.discardRectanglesEnable && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_DISCARD_RECTANGLE_EXT))
    {
        for (uint32_t i = 0u; i < m_context.getDiscardRectanglePropertiesEXT().maxDiscardRectangles; ++i)
            vk.cmdSetDiscardRectangleEXT(cmdBuffer, i, 1u, &scissor);
    }
    if (!m_params.rasterizerDiscardEnable && m_params.conservativeRasterization &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_CONSERVATIVE_RASTERIZATION_MODE_EXT))
        vk.cmdSetConservativeRasterizationModeEXT(cmdBuffer,
                                                  m_params.conservativeRasterizationOverestimate ?
                                                      vk::VK_CONSERVATIVE_RASTERIZATION_MODE_OVERESTIMATE_EXT :
                                                      vk::VK_CONSERVATIVE_RASTERIZATION_MODE_DISABLED_EXT);
    if (!m_params.rasterizerDiscardEnable && m_params.conservativeRasterization &&
        m_params.conservativeRasterizationOverestimate &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_EXTRA_PRIMITIVE_OVERESTIMATION_SIZE_EXT))
        vk.cmdSetExtraPrimitiveOverestimationSizeEXT(
            cmdBuffer,
            de::min(1.0f, m_context.getConservativeRasterizationPropertiesEXT().maxExtraPrimitiveOverestimationSize));
    if (m_params.depthClip && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_DEPTH_CLIP_ENABLE_EXT))
        vk.cmdSetDepthClipEnableEXT(cmdBuffer, VK_TRUE);
    if (m_params.sampleLocations && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_SAMPLE_LOCATIONS_ENABLE_EXT))
        vk.cmdSetSampleLocationsEnableEXT(cmdBuffer, m_params.sampleLocationsEnable ? VK_TRUE : VK_FALSE);
    vk::VkSampleLocationEXT sampleLocation                 = {0.5f, 0.5f};
    const vk::VkSampleLocationsInfoEXT sampleLocationsInfo = {
        vk::VK_STRUCTURE_TYPE_SAMPLE_LOCATIONS_INFO_EXT, // VkStructureType               sType;
        nullptr,                                         // const void*                   pNext;
        vk::VK_SAMPLE_COUNT_1_BIT,                       // VkSampleCountFlagBits         sampleLocationsPerPixel;
        {1u, 1u},                                        // VkExtent2D                    sampleLocationGridSize;
        1,                                               // uint32_t                      sampleLocationsCount;
        &sampleLocation,                                 // const VkSampleLocationEXT*    pSampleLocations;
    };
    if (m_params.sampleLocations && m_params.sampleLocationsEnable &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_SAMPLE_LOCATIONS_EXT))
        vk.cmdSetSampleLocationsEXT(cmdBuffer, &sampleLocationsInfo);
    if (m_params.provokingVertex && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_PROVOKING_VERTEX_MODE_EXT))
        vk.cmdSetProvokingVertexModeEXT(cmdBuffer, vk::VK_PROVOKING_VERTEX_MODE_FIRST_VERTEX_EXT);
    if (!m_params.rasterizerDiscardEnable && m_params.lineRasterization && m_params.lines && !m_params.meshShader)
    {
        if (hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_LINE_RASTERIZATION_MODE_EXT))
            vk.cmdSetLineRasterizationModeEXT(cmdBuffer, vk::VK_LINE_RASTERIZATION_MODE_RECTANGULAR_EXT);
        if (hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_LINE_STIPPLE_ENABLE_EXT))
            vk.cmdSetLineStippleEnableEXT(cmdBuffer, m_params.stippledLineEnable ? VK_TRUE : VK_FALSE);
        if (m_params.stippledLineEnable && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_LINE_STIPPLE_EXT))
            vk.cmdSetLineStipple(cmdBuffer, 1u, 0x1);
    }
    if (m_params.depthClipControl &&
        hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_DEPTH_CLIP_NEGATIVE_ONE_TO_ONE_EXT))
        vk.cmdSetDepthClipNegativeOneToOneEXT(cmdBuffer, VK_TRUE);
    vk::VkBool32 colorWriteEnable = m_params.colorWriteEnable ? VK_TRUE : VK_FALSE;
    if (m_params.colorWrite && hasDynamicState(dynamicStates, vk::VK_DYNAMIC_STATE_COLOR_WRITE_ENABLE_EXT))
        vk.cmdSetColorWriteEnableEXT(cmdBuffer, 1u, &colorWriteEnable);
}

bool ShaderObjectStateInstance::isInsidePrimitive(uint32_t i, uint32_t j, uint32_t width, uint32_t height)
{
    uint32_t xOffset = width / 4;
    uint32_t yOffset = height / 4;
    if (m_params.tessShader)
        xOffset /= 2;
    if (m_params.geomShader)
        yOffset /= 2;

    bool inside = false;
    if (m_params.lines)
    {
        if (m_params.stippledLineEnable)
        {
            if (m_params.tessShader && m_params.geomShader)
                inside = (j == 4 && i == 3) || (j == 20 && i == 3);
            else if (m_params.tessShader)
                inside = (j == 8 && i == 3);
            else if (m_params.geomShader)
                inside = (j == 3 && i == 8) || (j == 27 && i == 8);
            else
                inside = (j == 7 && i == 8) || (j == 23 && i == 8);
        }
        else
        {
            if (m_params.tessShader && m_params.geomShader)
                inside = m_params.lines && (i == 3 && (j >= 4 && j < 28));
            else if (m_params.tessShader)
                inside = m_params.lines && (i == 3 && (j >= 8 && j < 24));
            else if (m_params.geomShader)
                inside = m_params.lines && ((j == 3 || j == 27) && (i >= 8 && i < 24));
            else
                inside = m_params.lines && (i >= 8 && i < 24 && (j == 7 || j == 23));
        }
    }
    else
    {
        inside = !m_params.lines && (i >= xOffset && i < width - xOffset && j >= yOffset && j < height - yOffset);
    }
    return inside;
}

tcu::TestStatus ShaderObjectStateInstance::iterate(void)
{
    createDevice();

    const vk::InstanceInterface &instanceDriver = m_logicalDevice.getInstanceDriver();
    const vk::VkPhysicalDevice physDevice       = m_logicalDevice.getPhysicalDevice();

    const vk::DeviceInterface &vk   = m_logicalDevice.getDriver();
    const vk::VkDevice device       = *m_logicalDevice;
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const vk::VkQueue queue         = m_logicalDeviceQueue;
    auto &alloc                     = m_logicalDevice.getAllocator();
    const auto deviceExtensions =
        vk::removeUnsupportedShaderObjectExtensions(instanceDriver, physDevice, m_context.getDeviceExtensions());
    const bool tessellationSupported = m_context.getDeviceFeatures().tessellationShader;
    const bool geometrySupported     = m_context.getDeviceFeatures().geometryShader;
    tcu::TestLog &log                = m_context.getTestContext().getLog();

    vk::VkFormat colorAttachmentFormat        = vk::VK_FORMAT_R8G8B8A8_UNORM;
    vk::VkFormat depthStencilAttachmentFormat = findDSFormat(instanceDriver, physDevice);
    const auto subresourceRange  = makeImageSubresourceRange(vk::VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const auto subresourceLayers = vk::makeImageSubresourceLayers(vk::VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    auto depthSubresourceRange =
        vk::makeImageSubresourceRange(vk::VK_IMAGE_ASPECT_DEPTH_BIT | vk::VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u, 0u, 1u);
    const vk::VkRect2D renderArea = vk::makeRect2D(0, 0, 32, 32);
    vk::VkExtent3D extent         = {renderArea.extent.width, renderArea.extent.height, 1};

    const bool taskSupported = m_context.getMeshShaderFeaturesEXT().taskShader;
    const bool meshSupported = m_context.getMeshShaderFeaturesEXT().meshShader;
    const bool secondDraw    = !m_params.depthClamp && !m_params.depthClip;

    const vk::VkImageCreateInfo createInfo = {
        vk::VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType            sType
        nullptr,                                 // const void*                pNext
        0u,                                      // VkImageCreateFlags        flags
        vk::VK_IMAGE_TYPE_2D,                    // VkImageType                imageType
        colorAttachmentFormat,                   // VkFormat                    format
        {32, 32, 1},                             // VkExtent3D                extent
        1u,                                      // uint32_t                    mipLevels
        1u,                                      // uint32_t                    arrayLayers
        vk::VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits    samples
        vk::VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling            tiling
        vk::VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT, // VkImageUsageFlags        usage
        vk::VK_SHARING_MODE_EXCLUSIVE, // VkSharingMode            sharingMode
        0,                             // uint32_t                    queueFamilyIndexCount
        nullptr,                       // const uint32_t*            pQueueFamilyIndices
        vk::VK_IMAGE_LAYOUT_UNDEFINED  // VkImageLayout            initialLayout
    };

    vk::VkImageCreateFlags depthCreateFlags = 0u;
    if (m_params.sampleLocationsEnable)
        depthCreateFlags |= vk::VK_IMAGE_CREATE_SAMPLE_LOCATIONS_COMPATIBLE_DEPTH_BIT_EXT;

    const vk::VkImageCreateInfo depthCreateInfo = {
        vk::VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType            sType
        nullptr,                                 // const void*                pNext
        depthCreateFlags,                        // VkImageCreateFlags        flags
        vk::VK_IMAGE_TYPE_2D,                    // VkImageType                imageType
        depthStencilAttachmentFormat,            // VkFormat                    format
        {32, 32, 1},                             // VkExtent3D                extent
        1u,                                      // uint32_t                    mipLevels
        1u,                                      // uint32_t                    arrayLayers
        vk::VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits    samples
        vk::VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling            tiling
        vk::VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
            vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT, // VkImageUsageFlags        usage
        vk::VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode            sharingMode
        0,                                       // uint32_t                    queueFamilyIndexCount
        nullptr,                                 // const uint32_t*            pQueueFamilyIndices
        vk::VK_IMAGE_LAYOUT_UNDEFINED            // VkImageLayout            initialLayout
    };

    de::MovePtr<vk::ImageWithMemory> image = de::MovePtr<vk::ImageWithMemory>(
        new vk::ImageWithMemory(vk, device, alloc, createInfo, vk::MemoryRequirement::Any));
    const auto imageView =
        vk::makeImageView(vk, device, **image, vk::VK_IMAGE_VIEW_TYPE_2D, colorAttachmentFormat, subresourceRange);

    de::MovePtr<vk::ImageWithMemory> depthImage = de::MovePtr<vk::ImageWithMemory>(
        new vk::ImageWithMemory(vk, device, alloc, depthCreateInfo, vk::MemoryRequirement::Any));
    const auto depthImageView = vk::makeImageView(vk, device, **depthImage, vk::VK_IMAGE_VIEW_TYPE_2D,
                                                  depthStencilAttachmentFormat, depthSubresourceRange);

    const vk::VkDeviceSize colorOutputBufferSize =
        renderArea.extent.width * renderArea.extent.height * tcu::getPixelSize(vk::mapVkFormat(colorAttachmentFormat));
    de::MovePtr<vk::BufferWithMemory> colorOutputBuffer = de::MovePtr<vk::BufferWithMemory>(new vk::BufferWithMemory(
        vk, device, alloc, makeBufferCreateInfo(colorOutputBufferSize, vk::VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        vk::MemoryRequirement::HostVisible));

    const vk::Move<vk::VkCommandPool> cmdPool(vk::createCommandPool(vk, device, 0u, queueFamilyIndex));
    const vk::Move<vk::VkCommandBuffer> cmdBuffer(
        vk::allocateCommandBuffer(vk, device, *cmdPool, vk::VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    const vk::Unique<vk::VkDescriptorSetLayout> descriptorSetLayout(
        vk::DescriptorSetLayoutBuilder()
            .addSingleBinding(vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                              vk::VK_SHADER_STAGE_ALL_GRAPHICS | vk::VK_SHADER_STAGE_MESH_BIT_EXT)
            .build(vk, device));

    const vk::Unique<vk::VkDescriptorPool> descriptorPool(
        vk::DescriptorPoolBuilder()
            .addType(vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2u)
            .build(vk, device, vk::VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 2u));

    const vk::VkDeviceSize bufferSizeBytes = sizeof(uint32_t) * 8;
    const vk::Unique<vk::VkDescriptorSet> descriptorSet1(
        makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayout));
    const vk::Unique<vk::VkDescriptorSet> descriptorSet2(
        makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayout));
    const vk::BufferWithMemory outputBuffer1(
        vk, device, alloc, vk::makeBufferCreateInfo(bufferSizeBytes, vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vk::MemoryRequirement::HostVisible);
    const vk::BufferWithMemory outputBuffer2(
        vk, device, alloc, vk::makeBufferCreateInfo(bufferSizeBytes, vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vk::MemoryRequirement::HostVisible);

    const vk::VkDescriptorBufferInfo descriptorInfo1 =
        vk::makeDescriptorBufferInfo(*outputBuffer1, 0ull, bufferSizeBytes);
    const vk::VkDescriptorBufferInfo descriptorInfo2 =
        vk::makeDescriptorBufferInfo(*outputBuffer2, 0ull, bufferSizeBytes);
    vk::DescriptorSetUpdateBuilder()
        .writeSingle(*descriptorSet1, vk::DescriptorSetUpdateBuilder::Location::binding(0u),
                     vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &descriptorInfo1)
        .update(vk, device);
    vk::DescriptorSetUpdateBuilder()
        .writeSingle(*descriptorSet2, vk::DescriptorSetUpdateBuilder::Location::binding(0u),
                     vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &descriptorInfo2)
        .update(vk, device);

    const auto pipelineLayout = makePipelineLayout(vk, device, *descriptorSetLayout);

    const auto &binaries = m_context.getBinaryCollection();
    vk::Move<vk::VkPipeline> pipeline;
    vk::Move<vk::VkShaderEXT> meshShader;
    vk::Move<vk::VkShaderEXT> vertShader;
    vk::Move<vk::VkShaderEXT> tescShader;
    vk::Move<vk::VkShaderEXT> teseShader;
    vk::Move<vk::VkShaderEXT> geomShader;
    vk::Move<vk::VkShaderEXT> fragShader;

    if (m_params.pipeline)
    {
        vk::Move<vk::VkShaderModule> meshShaderModule;
        vk::Move<vk::VkShaderModule> vertShaderModule;
        vk::Move<vk::VkShaderModule> tescShaderModule;
        vk::Move<vk::VkShaderModule> teseShaderModule;
        vk::Move<vk::VkShaderModule> geomShaderModule;
        vk::Move<vk::VkShaderModule> fragShaderModule;
        if (m_params.meshShader)
            meshShaderModule = vk::createShaderModule(vk, device, binaries.get("mesh"));
        if (m_params.vertShader)
            vertShaderModule = vk::createShaderModule(vk, device, binaries.get("vert"));
        if (m_params.tessShader)
            tescShaderModule = vk::createShaderModule(vk, device, binaries.get("tesc"));
        if (m_params.tessShader)
            teseShaderModule = vk::createShaderModule(vk, device, binaries.get("tese"));
        if (m_params.geomShader)
            geomShaderModule = vk::createShaderModule(vk, device, binaries.get("geom"));
        if (m_params.fragShader)
            fragShaderModule = vk::createShaderModule(vk, device, binaries.get("frag"));

        const vk::VkPipelineVertexInputStateCreateInfo vertexInputState = {
            vk::VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, // VkStructureType sType;
            nullptr,                                                       // const void* pNext;
            (vk::VkPipelineVertexInputStateCreateFlags)0, // VkPipelineVertexInputStateCreateFlags flags;
            0u,                                           // uint32_t vertexBindingDescriptionCount;
            nullptr, // const VkVertexInputBindingDescription* pVertexBindingDescriptions;
            0u,      // uint32_t vertexAttributeDescriptionCount;
            nullptr  // const VkVertexInputAttributeDescription* pVertexAttributeDescriptions;
        };

        vk::VkPrimitiveTopology topology = vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        if (m_params.tessShader)
            topology = vk::VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
        else if (m_params.lines)
            topology = vk::VK_PRIMITIVE_TOPOLOGY_LINE_LIST;

        const vk::VkPipelineInputAssemblyStateCreateInfo inputAssemblyState = {
            vk::VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, // VkStructureType sType;
            nullptr,                                                         // const void* pNext;
            (vk::VkPipelineInputAssemblyStateCreateFlags)0, // VkPipelineInputAssemblyStateCreateFlags flags;
            topology,                                       // VkPrimitiveTopology topology;
            VK_FALSE                                        // VkBool32 primitiveRestartEnable;
        };

        const vk::VkPipelineTessellationStateCreateInfo tessellationState = {
            vk::VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO, // VkStructureType sType;
            nullptr,                                                       // const void* pNext;
            (vk::VkPipelineTessellationStateCreateFlags)0u, // VkPipelineTessellationStateCreateFlags flags;
            4u                                              // uint32_t patchControlPoints;
        };

        const vk::VkPipelineRasterizationDepthClipStateCreateInfoEXT depthClipState = {
            vk::VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_DEPTH_CLIP_STATE_CREATE_INFO_EXT, // VkStructureType sType;
            nullptr,                                                                       // const void* pNext;
            (vk::VkPipelineRasterizationDepthClipStateCreateFlagsEXT)0u, // VkPipelineRasterizationDepthClipStateCreateFlagsEXT flags;
            m_params.depthClip                                           // VkBool32 depthClipEnable;
        };

        // VUID-VkGraphicsPipelineCreateInfo-pDynamicState-09639
        const vk::VkPipelineRasterizationConservativeStateCreateInfoEXT conservativeRasterizationState = {
            vk::VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_CONSERVATIVE_STATE_CREATE_INFO_EXT, // VkStructureType sType;
            m_params.depthClip ? &depthClipState : nullptr,                                  // const void* pNext;
            (vk::VkPipelineRasterizationConservativeStateCreateFlagsEXT)0u, // VkPipelineRasterizationConservativeStateCreateFlagsEXT flags;
            m_params.conservativeRasterizationOverestimate ?
                vk::VK_CONSERVATIVE_RASTERIZATION_MODE_OVERESTIMATE_EXT :
                vk::VK_CONSERVATIVE_RASTERIZATION_MODE_DISABLED_EXT, // VkConservativeRasterizationModeEXT conservativeRasterizationMode;
            0.0f                                                     // float extraPrimitiveOverestimationSize;
        };

        const vk::VkPipelineRasterizationStateCreateInfo rasterizationState = {
            vk::VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, // VkStructureType sType;
            m_params.conservativeRasterization ?
                static_cast<const void *>(&conservativeRasterizationState) :
                (m_params.depthClip ? static_cast<const void *>(&depthClipState) : nullptr), // const void* pNext;
            (vk::VkPipelineRasterizationStateCreateFlags)0, // VkPipelineRasterizationStateCreateFlags flags;
            m_params.depthClamp,                            // VkBool32 depthClampEnable;
            m_params.rasterizerDiscardEnable,               // VkBool32 rasterizerDiscardEnable;
            vk::VK_POLYGON_MODE_FILL,                       // VkPolygonMode polygonMode;
            (vk::VkCullModeFlags)m_params.cullMode,         // VkCullModeFlags cullMode;
            vk::VK_FRONT_FACE_CLOCKWISE,                    // VkFrontFace frontFace;
            m_params.depthBiasEnable ? VK_TRUE : VK_FALSE,  // VkBool32 depthBiasEnable;
            0.0f,                                           // float depthBiasConstantFactor;
            0.0f,                                           // float depthBiasClamp;
            0.0f,                                           // float depthBiasSlopeFactor;
            1.0f                                            // float lineWidth;
        };

        const vk::VkPipelineMultisampleStateCreateInfo multisampleState = {
            vk::VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, // VkStructureType                            sType
            nullptr,                                       // const void*                                pNext
            (vk::VkPipelineMultisampleStateCreateFlags)0u, // VkPipelineMultisampleStateCreateFlags    flags
            vk::VK_SAMPLE_COUNT_1_BIT, // VkSampleCountFlagBits                    rasterizationSamples
            VK_FALSE,                  // VkBool32                                    sampleShadingEnable
            1.0f,                      // float                                    minSampleShading
            nullptr,                   // const VkSampleMask*                        pSampleMask
            VK_FALSE,                  // VkBool32                                    alphaToCoverageEnable
            m_params.alphaToOne ? VK_TRUE : VK_FALSE // VkBool32                                    alphaToOneEnable
        };

        const auto stencilOp = (m_params.stencilTestEnable ? vk::VK_STENCIL_OP_REPLACE : vk::VK_STENCIL_OP_KEEP);
        const auto stencilCompareOp =
            (m_params.stencilTestEnable ? vk::VK_COMPARE_OP_GREATER : vk::VK_COMPARE_OP_ALWAYS);

        const vk::VkStencilOpState stencilOpState = vk::makeStencilOpState(stencilOp,        // stencil fail
                                                                           stencilOp,        // depth & stencil pass
                                                                           stencilOp,        // depth only fail
                                                                           stencilCompareOp, // compare op
                                                                           0u,               // compare mask
                                                                           0u,               // write mask
                                                                           0u);              // reference

        const vk::VkPipelineDepthStencilStateCreateInfo depthStencilState{
            vk::VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, // VkStructureType                          sType
            nullptr,                                        // const void*                              pNext
            (vk::VkPipelineDepthStencilStateCreateFlags)0u, // VkPipelineDepthStencilStateCreateFlags   flags
            m_params.depthTestEnable ? VK_TRUE : VK_FALSE,  // VkBool32                                 depthTestEnable
            m_params.depthWriteEnable,                      // VkBool32                                 depthWriteEnable
            vk::VK_COMPARE_OP_LESS,                         // VkCompareOp                              depthCompareOp
            m_params.depthBoundsTestEnable ? VK_TRUE :
                                             VK_FALSE, // VkBool32                                 depthBoundsTestEnable
            m_params.stencilTestEnable ? VK_TRUE :
                                         VK_FALSE, // VkBool32                                 stencilTestEnable
            stencilOpState,                        // VkStencilOpState                         front
            stencilOpState,                        // VkStencilOpState                         back
            0.0f,                                  // float                                    minDepthBounds
            1.0f,                                  // float                                    maxDepthBounds
        };

        const vk::VkPipelineColorBlendAttachmentState colorBlendAttState = {
            m_params.colorBlendEnable ? VK_TRUE : VK_FALSE, // VkBool32 blendEnable;
            vk::VK_BLEND_FACTOR_ONE,                        // VkBlendFactor srcColorBlendFactor;
            vk::VK_BLEND_FACTOR_ZERO,                       // VkBlendFactor dstColorBlendFactor;
            vk::VK_BLEND_OP_ADD,                            // VkBlendOp colorBlendOp;
            vk::VK_BLEND_FACTOR_ONE,                        // VkBlendFactor srcAlphaBlendFactor;
            vk::VK_BLEND_FACTOR_ZERO,                       // VkBlendFactor dstAlphaBlendFactor;
            vk::VK_BLEND_OP_ADD,                            // VkBlendOp alphaBlendOp;
            vk::VK_COLOR_COMPONENT_R_BIT | vk::VK_COLOR_COMPONENT_G_BIT | vk::VK_COLOR_COMPONENT_B_BIT |
                vk::VK_COLOR_COMPONENT_A_BIT, // VkColorComponentFlags colorWriteMask;
        };

        const uint32_t colorAttachmentCount             = 2;
        const vk::VkPhysicalDeviceProperties properties = vk::getPhysicalDeviceProperties(instanceDriver, physDevice);
        std::vector<vk::VkBool32> colorWriteEnables(properties.limits.maxColorAttachments);
        for (uint32_t i = 0; i < properties.limits.maxColorAttachments; ++i)
        {
            colorWriteEnables[i] = i < colorAttachmentCount ? VK_TRUE : VK_FALSE;
        }
        const vk::VkPipelineColorWriteCreateInfoEXT colorWriteState = {
            vk::VK_STRUCTURE_TYPE_PIPELINE_COLOR_WRITE_CREATE_INFO_EXT, // VkStructureType sType;
            nullptr,                                                    // const void* pNext;
            (uint32_t)colorWriteEnables.size(),                         // uint32_t attachmentCount;
            colorWriteEnables.data()                                    // const VkBool32* pColorWriteEnables;
        };

        const vk::VkPipelineColorBlendStateCreateInfo colorBlendState = {
            vk::VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, // VkStructureType sType;
            m_params.colorWrite ? &colorWriteState : nullptr,             // const void* pNext;
            (vk::VkPipelineColorBlendStateCreateFlags)0,                  // VkPipelineColorBlendStateCreateFlags flags;
            m_params.logicOpEnable ? VK_TRUE : VK_FALSE,                  // VkBool32 logicOpEnable;
            vk::VK_LOGIC_OP_COPY,                                         // VkLogicOp logicOp;
            1u,                                                           // uint32_t attachmentCount;
            &colorBlendAttState,      // const VkPipelineColorBlendAttachmentState* pAttachments;
            {0.0f, 0.0f, 0.0f, 0.0f}, // float blendConstants[4];
        };

        vk::VkViewport viewport = {
            0, 0, 32, 32, 0.0f, 1.0f,
        };
        vk::VkRect2D scissor = {{0, 0}, {32, 32}};

        const auto &edsFeatures          = m_context.getExtendedDynamicStateFeaturesEXT();
        uint32_t viewportAndScissorCount = edsFeatures.extendedDynamicState ? 0u : 1u;

        const vk::VkPipelineViewportDepthClipControlCreateInfoEXT depthClipControlState = {
            vk::VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT, // VkStructureType sType;
            nullptr,                                                                    // const void* pNext;
            VK_TRUE,                                                                    // VkBool32 negativeOneToOne;
        };

        const vk::VkPipelineViewportStateCreateInfo viewportState = {
            vk::VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, // VkStructureType                                    sType
            m_params.depthClipControl ? &depthClipControlState :
                                        nullptr,       // const void*                                        pNext
            (vk::VkPipelineViewportStateCreateFlags)0, // VkPipelineViewportStateCreateFlags                flags
            viewportAndScissorCount, // uint32_t                                            viewportCount
            &viewport,               // const VkViewport*                                pViewports
            viewportAndScissorCount, // uint32_t                                            scissorCount
            &scissor                 // const VkRect2D*                                    pScissors
        };

        const auto dynamicStates = getDynamicStates();

        const vk::VkPipelineDynamicStateCreateInfo dynamicState = {
            vk::VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, // VkStructureType                                sType
            nullptr,                        // const void*                                    pNext
            0u,                             // VkPipelineDynamicStateCreateFlags            flags
            (uint32_t)dynamicStates.size(), // uint32_t                                        dynamicStateCount
            dynamicStates.data(),           // const VkDynamicState*                        pDynamicStates
        };

        const vk::VkPipelineRenderingCreateInfo pipelineRenderingCreateInfo = {
            vk::VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, // VkStructureType    sType
            nullptr,                                              // const void*        pNext
            0u,                                                   // uint32_t            viewMask
            1u,                                                   // uint32_t            colorAttachmentCount
            &colorAttachmentFormat,                               // const VkFormat*    pColorAttachmentFormats
            depthStencilAttachmentFormat,                         // VkFormat            depthAttachmentFormat
            depthStencilAttachmentFormat,                         // VkFormat            stencilAttachmentFormat
        };

        if (m_params.meshShader)
            pipeline = vk::makeGraphicsPipeline(vk, device, *pipelineLayout, VK_NULL_HANDLE, *meshShaderModule,
                                                *fragShaderModule, VK_NULL_HANDLE, {}, {}, 0u, &rasterizationState,
                                                &multisampleState, &depthStencilState, &colorBlendState, &dynamicState,
                                                0u, &pipelineRenderingCreateInfo);
        else
            pipeline = vk::makeGraphicsPipeline(
                vk, device, *pipelineLayout, *vertShaderModule, *tescShaderModule, *teseShaderModule, *geomShaderModule,
                *fragShaderModule, VK_NULL_HANDLE, 0u, &vertexInputState, &inputAssemblyState, &tessellationState,
                &viewportState, &rasterizationState, &multisampleState, &depthStencilState, &colorBlendState,
                &dynamicState, &pipelineRenderingCreateInfo);
    }
    else
    {
        if (m_params.meshShader)
        {
            auto meshShaderCreateInfo =
                vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_MESH_BIT_EXT, binaries.get("mesh"), tessellationSupported,
                                         geometrySupported, &*descriptorSetLayout);
            meshShaderCreateInfo.flags = vk::VK_SHADER_CREATE_NO_TASK_SHADER_BIT_EXT;
            meshShader                 = vk::createShader(vk, device, meshShaderCreateInfo);
        }
        if (m_params.vertShader)
            vertShader = vk::createShader(vk, device,
                                          vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_VERTEX_BIT, binaries.get("vert"),
                                                                   tessellationSupported, geometrySupported,
                                                                   &*descriptorSetLayout));
        if (m_params.tessShader)
            tescShader = vk::createShader(vk, device,
                                          vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,
                                                                   binaries.get("tesc"), tessellationSupported,
                                                                   geometrySupported, &*descriptorSetLayout));
        if (m_params.tessShader)
            teseShader = vk::createShader(vk, device,
                                          vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT,
                                                                   binaries.get("tese"), tessellationSupported,
                                                                   geometrySupported, &*descriptorSetLayout));
        if (m_params.geomShader)
            geomShader = vk::createShader(vk, device,
                                          vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_GEOMETRY_BIT,
                                                                   binaries.get("geom"), tessellationSupported,
                                                                   geometrySupported, &*descriptorSetLayout));
        if (m_params.fragShader)
            fragShader = vk::createShader(vk, device,
                                          vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_FRAGMENT_BIT,
                                                                   binaries.get("frag"), tessellationSupported,
                                                                   geometrySupported, &*descriptorSetLayout));
    }

    const vk::VkDeviceSize tfBufSize = 4 * sizeof(tcu::Vec4);
    vk::Move<vk::VkBuffer> tfBuf;
    de::MovePtr<vk::Allocation> tfBufAllocation;
    const vk::VkMemoryBarrier tfMemoryBarrier =
        vk::makeMemoryBarrier(vk::VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT, vk::VK_ACCESS_HOST_READ_BIT);
    if (m_params.geometryStreams)
    {
        const vk::VkBufferCreateInfo tfBufCreateInfo = vk::makeBufferCreateInfo(
            tfBufSize, vk::VK_BUFFER_USAGE_TRANSFER_SRC_BIT | vk::VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT);
        tfBuf = createBuffer(vk, device, &tfBufCreateInfo);
        tfBufAllocation =
            alloc.allocate(getBufferMemoryRequirements(vk, device, *tfBuf), vk::MemoryRequirement::HostVisible);
        vk.bindBufferMemory(device, *tfBuf, tfBufAllocation->getMemory(), tfBufAllocation->getOffset());
    }

    const vk::VkClearValue clearValue      = vk::makeClearValueColor({0.0f, 0.0f, 0.0f, 0.0f});
    const vk::VkClearValue clearDepthValue = vk::makeClearValueDepthStencil(1.0f, 0u);
    vk::beginCommandBuffer(vk, *cmdBuffer);

    vk.cmdBindDescriptorSets(*cmdBuffer, vk::VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout.get(), 0, 1,
                             &descriptorSet1.get(), 0, nullptr);

    vk::VkImageMemoryBarrier preImageBarrier = vk::makeImageMemoryBarrier(
        vk::VK_ACCESS_NONE, vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, vk::VK_IMAGE_LAYOUT_UNDEFINED,
        vk::VK_IMAGE_LAYOUT_GENERAL, **image, subresourceRange);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                          vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, (vk::VkDependencyFlags)0u, 0u, nullptr, 0u,
                          nullptr, 1u, &preImageBarrier);

    vk::VkImageMemoryBarrier preDepthImageBarrier = vk::makeImageMemoryBarrier(
        vk::VK_ACCESS_NONE, vk::VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, vk::VK_IMAGE_LAYOUT_UNDEFINED,
        vk::VK_IMAGE_LAYOUT_GENERAL, **depthImage, depthSubresourceRange);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                          vk::VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, (vk::VkDependencyFlags)0u, 0u, nullptr, 0u,
                          nullptr, 1u, &preDepthImageBarrier);

    vk::beginRendering(vk, *cmdBuffer, *imageView, *depthImageView, true, renderArea, clearValue, clearDepthValue,
                       vk::VK_IMAGE_LAYOUT_GENERAL, vk::VK_IMAGE_LAYOUT_GENERAL, vk::VK_ATTACHMENT_LOAD_OP_CLEAR);

    if (m_params.pipeline)
    {
        vk.cmdBindPipeline(*cmdBuffer, vk::VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);
    }
    else
    {
        if (m_params.meshShader)
        {
            vk::VkShaderStageFlagBits stages[] = {
                vk::VK_SHADER_STAGE_MESH_BIT_EXT,
                vk::VK_SHADER_STAGE_FRAGMENT_BIT,
            };
            vk::VkShaderEXT shaders[] = {
                *meshShader,
                *fragShader,
            };
            vk::bindNullRasterizationShaders(vk, *cmdBuffer, m_context.getDeviceFeatures());
            vk.cmdBindShadersEXT(*cmdBuffer, 2, stages, shaders);
        }
        else
        {
            vk::bindGraphicsShaders(vk, *cmdBuffer, *vertShader, *tescShader, *teseShader, *geomShader, *fragShader,
                                    taskSupported, meshSupported);
        }
    }
    setDynamicStates(vk, *cmdBuffer);

    if (m_params.geometryStreams)
    {
        vk::VkDeviceSize offset = 0u;
        vk.cmdBindTransformFeedbackBuffersEXT(*cmdBuffer, 0, 1, &*tfBuf, &offset, &tfBufSize);
        vk.cmdBeginTransformFeedbackEXT(*cmdBuffer, 0, 0u, nullptr, nullptr);
    }

    if (m_params.meshShader)
    {
        if (secondDraw)
            vk.cmdDrawMeshTasksEXT(*cmdBuffer, 2, 1, 1);
        else
            vk.cmdDrawMeshTasksEXT(*cmdBuffer, 1, 1, 1);
    }
    else
    {
        vk.cmdDraw(*cmdBuffer, 4, 1, 0, 0);
        if (secondDraw)
        {
            vk.cmdBindDescriptorSets(*cmdBuffer, vk::VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout.get(), 0, 1,
                                     &descriptorSet2.get(), 0, nullptr);
            vk.cmdDraw(*cmdBuffer, 4, 1, 0, 1);
        }
    }
    if (m_params.geometryStreams)
        vk.cmdEndTransformFeedbackEXT(*cmdBuffer, 0, 0u, nullptr, nullptr);
    vk::endRendering(vk, *cmdBuffer);

    vk::VkImageMemoryBarrier postImageBarrier =
        vk::makeImageMemoryBarrier(vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, vk::VK_ACCESS_TRANSFER_READ_BIT,
                                   vk::VK_IMAGE_LAYOUT_GENERAL, vk::VK_IMAGE_LAYOUT_GENERAL, **image, subresourceRange);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          vk::VK_PIPELINE_STAGE_TRANSFER_BIT, (vk::VkDependencyFlags)0u, 0u, nullptr, 0u, nullptr, 1u,
                          &postImageBarrier);

    vk::VkImageMemoryBarrier postDepthImageBarrier = vk::makeImageMemoryBarrier(
        vk::VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, vk::VK_ACCESS_TRANSFER_READ_BIT, vk::VK_IMAGE_LAYOUT_GENERAL,
        vk::VK_IMAGE_LAYOUT_GENERAL, **depthImage, depthSubresourceRange);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, vk::VK_PIPELINE_STAGE_TRANSFER_BIT,
                          (vk::VkDependencyFlags)0u, 0u, nullptr, 0u, nullptr, 1u, &postDepthImageBarrier);

    vk::VkBufferMemoryBarrier bufferBarrier = vk::makeBufferMemoryBarrier(
        vk::VK_ACCESS_SHADER_WRITE_BIT, vk::VK_ACCESS_HOST_READ_BIT, *outputBuffer1, 0u, bufferSizeBytes);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, vk::VK_PIPELINE_STAGE_HOST_BIT,
                          (vk::VkDependencyFlags)0u, 0u, nullptr, 1u, &bufferBarrier, 0u, nullptr);
    if (secondDraw)
    {
        bufferBarrier.buffer = *outputBuffer2;
        vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, vk::VK_PIPELINE_STAGE_HOST_BIT,
                              (vk::VkDependencyFlags)0u, 0u, nullptr, 1u, &bufferBarrier, 0u, nullptr);
    }

    if (m_params.geometryStreams)
        vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_TRANSFORM_FEEDBACK_BIT_EXT,
                              vk::VK_PIPELINE_STAGE_HOST_BIT, 0u, 1u, &tfMemoryBarrier, 0u, nullptr, 0u, nullptr);

    const vk::VkBufferImageCopy copyRegion = vk::makeBufferImageCopy(extent, subresourceLayers);
    vk.cmdCopyImageToBuffer(*cmdBuffer, **image, vk::VK_IMAGE_LAYOUT_GENERAL, **colorOutputBuffer, 1u, &copyRegion);

    const vk::VkBufferMemoryBarrier copyBufferBarrier = vk::makeBufferMemoryBarrier(
        vk::VK_ACCESS_TRANSFER_WRITE_BIT, vk::VK_ACCESS_HOST_READ_BIT, **colorOutputBuffer, 0u, VK_WHOLE_SIZE);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_TRANSFER_BIT, vk::VK_PIPELINE_STAGE_HOST_BIT,
                          (vk::VkDependencyFlags)0u, 0u, nullptr, 1u, &copyBufferBarrier, 0u, nullptr);

    vk::endCommandBuffer(vk, *cmdBuffer);
    vk::submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    invalidateAlloc(vk, device, colorOutputBuffer->getAllocation());

    tcu::ConstPixelBufferAccess resultBuffer = tcu::ConstPixelBufferAccess(
        vk::mapVkFormat(colorAttachmentFormat), renderArea.extent.width, renderArea.extent.height, 1,
        (const void *)colorOutputBuffer->getAllocation().getHostPtr());

    const int32_t width   = resultBuffer.getWidth();
    const int32_t height  = resultBuffer.getHeight();
    const float threshold = 1.0f / 256.0f;
    tcu::Vec4 whiteColor  = tcu::Vec4(0.75f);
    tcu::Vec4 blackColor  = tcu::Vec4(0.0f);

    const vk::Allocation &outputBufferAllocation = outputBuffer1.getAllocation();
    invalidateAlloc(vk, device, outputBufferAllocation);

    const uint32_t *bufferPtr = static_cast<uint32_t *>(outputBufferAllocation.getHostPtr());

    if (m_params.geometryStreams)
    {
        invalidateAlloc(vk, device, *tfBufAllocation);
        const float *tfData = static_cast<float *>(tfBufAllocation->getHostPtr());
        uint32_t count      = m_params.lines ? 2 : 3;
        for (uint32_t i = 0; i < count; ++i)
        {
            for (uint32_t j = 0; j < 4; ++j)
            {
                if (tfData[i * 4 + j] != float(i + 1))
                {
                    return tcu::TestStatus::fail("Fail");
                }
            }
        }
        return tcu::TestStatus::pass("Pass");
    }

    if (m_params.vertShader)
    {
        if (bufferPtr[0] != 1u)
        {
            log << tcu::TestLog::Message << "Buffer value at index 0 was expected to be 1, but was[" << bufferPtr[0]
                << tcu::TestLog::EndMessage;
            return tcu::TestStatus::fail("Fail");
        }
    }

    if (m_params.tessShader)
    {
        if (bufferPtr[1] != 2u)
        {
            log << tcu::TestLog::Message << "Buffer value at index 1 was expected to be 2, but was[" << bufferPtr[1]
                << tcu::TestLog::EndMessage;
            return tcu::TestStatus::fail("Fail");
        }
        if (bufferPtr[2] != 3u)
        {
            log << tcu::TestLog::Message << "Buffer value at index 2 was expected to be 3, but was[" << bufferPtr[2]
                << tcu::TestLog::EndMessage;
            return tcu::TestStatus::fail("Fail");
        }
    }

    if (m_params.geomShader)
    {
        if (bufferPtr[3] != 4u)
        {
            log << tcu::TestLog::Message << "Buffer value at index 3 was expected to be 4, but was[" << bufferPtr[3]
                << tcu::TestLog::EndMessage;
            return tcu::TestStatus::fail("Fail");
        }
    }

    vk::VkCullModeFlagBits culled = m_params.meshShader ? vk::VK_CULL_MODE_BACK_BIT : vk::VK_CULL_MODE_FRONT_BIT;

    if (m_params.fragShader && !m_params.rasterizerDiscardEnable)
    {
        bool usesSrcOneDstOneBlending =
            (!m_params.pipeline && m_params.fragShader && !m_params.rasterizerDiscardEnable) ||
            hasDynamicState(getDynamicStates(), vk::VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT);

        for (int32_t j = 0; j < height; ++j)
        {
            for (int32_t i = 0; i < width; ++i)
            {
                const tcu::Vec4 color = resultBuffer.getPixel(i, j).asFloat();

                tcu::Vec4 expectedColor = blackColor;
                bool inside             = isInsidePrimitive(i, j, width, height);
                if (m_params.conservativeRasterization && m_params.conservativeRasterizationOverestimate && !inside)
                    continue;
                if (inside &&
                    ((m_params.cullMode != vk::VK_CULL_MODE_FRONT_AND_BACK && m_params.cullMode != culled) ||
                     m_params.lines) &&
                    (!m_params.colorWrite || m_params.colorWriteEnable))
                {
                    if (!m_params.depthBoundsTestEnable && (!m_params.depthClip || i < 16) &&
                        !m_params.discardRectanglesEnable)
                    {
                        expectedColor = whiteColor;
                        if (m_params.alphaToOne)
                            expectedColor.w() = 1.0f;
                        if (m_params.colorBlendEnable && secondDraw && !m_params.logicOpEnable &&
                            !m_params.stencilTestEnable)
                        {
                            if (usesSrcOneDstOneBlending)
                            {
                                // using src_factor=ONE dst_factor=ONE blending from dynamic state
                                expectedColor = tcu::Vec4(1.0f);
                            }
                            // otherwise dst_factor=ZERO, so expect 'whiteColor'
                        }
                    }
                }

                if (deFloatAbs(color.x() - expectedColor.x()) > threshold ||
                    deFloatAbs(color.y() - expectedColor.y()) > threshold ||
                    deFloatAbs(color.z() - expectedColor.z()) > threshold ||
                    deFloatAbs(color.w() - expectedColor.w()) > threshold)
                {
                    log << tcu::TestLog::Message << "Color at (" << i << ", " << j << ") is expected to be ("
                        << expectedColor << "), but was (" << color << ")" << tcu::TestLog::EndMessage;
                    return tcu::TestStatus::fail("Fail");
                }
            }
        }
    }

    if (m_params.fragShader && !m_params.rasterizerDiscardEnable)
    {
        const auto depthBuffer =
            readDepthAttachment(vk, device, queue, queueFamilyIndex, alloc, **depthImage, depthStencilAttachmentFormat,
                                tcu::UVec2(width, height), vk::VK_IMAGE_LAYOUT_GENERAL);
        const auto depthAccess = depthBuffer->getAccess();
        const auto stencilBuffer =
            readStencilAttachment(vk, device, queue, queueFamilyIndex, alloc, **depthImage,
                                  depthStencilAttachmentFormat, tcu::UVec2(width, height), vk::VK_IMAGE_LAYOUT_GENERAL);
        const auto stencilAccess = stencilBuffer->getAccess();

        const float depthEpsilon = 0.02f;
        for (int32_t j = 0; j < height; ++j)
        {
            for (int32_t i = 0; i < width; ++i)
            {
                const float depth = depthAccess.getPixDepth(i, j);
                const int stencil = stencilAccess.getPixStencil(i, j);
                bool inside       = isInsidePrimitive(i, j, width, height);
                if (m_params.conservativeRasterization && m_params.conservativeRasterizationOverestimate && !inside)
                    continue;
                if (inside && ((m_params.depthTestEnable && m_params.depthWriteEnable) || m_params.stencilTestEnable) &&
                    !m_params.depthBoundsTestEnable && !m_params.discardRectanglesEnable &&
                    ((m_params.cullMode != vk::VK_CULL_MODE_FRONT_AND_BACK && m_params.cullMode != culled) ||
                     m_params.lines))
                {
                    float depthMin = 0.4f - depthEpsilon;
                    float depthMax = 0.6f + depthEpsilon;
                    if (m_params.stencilTestEnable)
                    {
                        depthMin = 0.7f - depthEpsilon;
                        depthMax = 0.9f + depthEpsilon;
                    }
                    if (m_params.depthClamp)
                    {
                        depthMin = 0.35f - depthEpsilon;
                        depthMax = 0.45f + depthEpsilon;
                    }
                    if (m_params.depthClip)
                    {
                        depthMin = 0.9f - depthEpsilon;
                        depthMax = 1.0f + depthEpsilon;
                    }
                    if (m_params.depthClipControl)
                    {
                        depthMin = 0.7f - depthEpsilon;
                        depthMax = 1.0f + depthEpsilon;
                    }
                    if (m_params.depthBiasEnable)
                    {
                        if (m_params.lines)
                        {
                            depthMin += 0.004f;
                            depthMax += 0.004f;
                        }
                        else
                        {
                            depthMin += 0.03f;
                            depthMax += 0.03f;
                        }
                    }
                    if (!m_params.depthTestEnable)
                    {
                        depthMin = 1.0f - depthEpsilon;
                        depthMax = 1.0f + depthEpsilon;
                    }

                    if (depth < depthMin || depth > depthMax)
                    {
                        log << tcu::TestLog::Message << "Depth at (" << i << ", " << j
                            << ") is expected to be between 0.4f and 0.6f, but was (" << depth << ")"
                            << tcu::TestLog::EndMessage;
                        return tcu::TestStatus::fail("Fail");
                    }
                    if (m_params.stencilTestEnable && (!m_params.depthClip || i < 16))
                    {
                        if (stencil != 255)
                        {
                            log << tcu::TestLog::Message << "Stencil at (" << i << ", " << j
                                << ") is expected to be 255, but was (" << stencil << ")" << tcu::TestLog::EndMessage;
                            return tcu::TestStatus::fail("Fail");
                        }
                    }
                }
                else
                {
                    if (deFloatAbs(depth - 1.0f) > depthEpsilon)
                    {
                        log << tcu::TestLog::Message << "Depth at (" << i << ", " << j
                            << ") is expected to be 1.0f, but was (" << depth << ")" << tcu::TestLog::EndMessage;
                        return tcu::TestStatus::fail("Fail");
                    }
                    if (m_params.stencilTestEnable)
                    {
                        if (stencil != 0)
                        {
                            log << tcu::TestLog::Message << "Stencil at (" << i << ", " << j
                                << ") is expected to be 0, but was (" << stencil << ")" << tcu::TestLog::EndMessage;
                            return tcu::TestStatus::fail("Fail");
                        }
                    }
                }
            }
        }
    }

    if (m_params.meshShader)
    {
        if (bufferPtr[4] != 5u)
        {
            log << tcu::TestLog::Message << "Buffer value at index 5 was expected to be 6, but was[" << bufferPtr[5]
                << tcu::TestLog::EndMessage;
            return tcu::TestStatus::fail("Fail");
        }
    }

    return tcu::TestStatus::pass("Pass");
}

class ShaderObjectStateCase : public vkt::TestCase
{
public:
    ShaderObjectStateCase(tcu::TestContext &testCtx, const std::string &name, const StateTestParams &testParams)
        : vkt::TestCase(testCtx, name)
        , m_params(testParams)
    {
    }
    virtual ~ShaderObjectStateCase(void)
    {
    }

    void checkSupport(vkt::Context &context) const override;
    virtual void initPrograms(vk::SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new ShaderObjectStateInstance(context, m_params);
    }

    const StateTestParams m_params;
};

void ShaderObjectStateCase::checkSupport(Context &context) const
{
    const auto &edsFeatures  = context.getExtendedDynamicStateFeaturesEXT();
    const auto &eds2Features = context.getExtendedDynamicState2FeaturesEXT();
    const auto &eds3Features = context.getExtendedDynamicState3FeaturesEXT();

    const auto &vki           = context.getInstanceInterface();
    const auto physicalDevice = context.getPhysicalDevice();
    if (findDSFormat(vki, physicalDevice) == vk::VK_FORMAT_UNDEFINED)
        TCU_THROW(NotSupportedError, "Required depth/stencil format not supported");

    if (!m_params.pipeline)
        context.requireDeviceFunctionality("VK_EXT_shader_object");
    else
        context.requireDeviceFunctionality("VK_KHR_dynamic_rendering");

    if (!context.getDeviceFeatures().vertexPipelineStoresAndAtomics)
        TCU_THROW(NotSupportedError, "vertexPipelineStoresAndAtomics not supported");

    if (m_params.logicOp)
    {
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_LOGIC_OP);
        if (m_params.pipeline && !eds2Features.extendedDynamicState2LogicOp)
            TCU_THROW(NotSupportedError, "extendedDynamicState2LogicOp not supported");
    }
    if (m_params.alphaToOne)
    {
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_ALPHA_TO_ONE);
        if (m_params.pipeline && !eds3Features.extendedDynamicState3AlphaToOneEnable)
            TCU_THROW(NotSupportedError, "extendedDynamicState3AlphaToOneEnable not supported");
    }
    if (m_params.depthBounds)
    {
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_DEPTH_BOUNDS);
        if (m_params.pipeline && !edsFeatures.extendedDynamicState)
            TCU_THROW(NotSupportedError, "extendedDynamicState not supported");
    }
    if (m_params.depthClamp)
    {
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_DEPTH_CLAMP);
        if (m_params.pipeline && !eds3Features.extendedDynamicState3DepthClampEnable)
            TCU_THROW(NotSupportedError, "extendedDynamicState3DepthClampEnable not supported");
    }
    if (m_params.depthClip)
    {
        context.requireDeviceFunctionality("VK_EXT_depth_clip_enable");
        if (!context.getDepthClipEnableFeaturesEXT().depthClipEnable)
            TCU_THROW(NotSupportedError, "depthClipEnable not supported");
        if (m_params.pipeline && !eds3Features.extendedDynamicState3DepthClipEnable)
            TCU_THROW(NotSupportedError, "extendedDynamicState3DepthClipEnable not supported");
    }
    if (m_params.depthClipControl)
    {
        context.requireDeviceFunctionality("VK_EXT_depth_clip_control");
        if (!context.getDepthClipControlFeaturesEXT().depthClipControl)
            TCU_THROW(NotSupportedError, "depthClipControl not supported");
        if (m_params.pipeline && !eds3Features.extendedDynamicState3DepthClipNegativeOneToOne)
            TCU_THROW(NotSupportedError, "extendedDynamicState3DepthClipNegativeOneToOne not supported");
    }
    if (m_params.colorWrite)
    {
        context.requireDeviceFunctionality("VK_EXT_color_write_enable");
        if (!context.getColorWriteEnableFeaturesEXT().colorWriteEnable)
            TCU_THROW(NotSupportedError, "colorWriteEnable not supported");
    }
    if (m_params.geometryStreams)
    {
        context.requireDeviceFunctionality("VK_EXT_transform_feedback");
        if (!context.getTransformFeedbackFeaturesEXT().geometryStreams)
            TCU_THROW(NotSupportedError, "geometryStreams not supported");
        if (m_params.pipeline && !eds3Features.extendedDynamicState3RasterizationStream)
            TCU_THROW(NotSupportedError, "extendedDynamicState3RasterizationStream not supported");
    }
    if (m_params.discardRectangles)
    {
        context.requireDeviceFunctionality("VK_EXT_discard_rectangles");

        uint32_t propertyCount = 0u;
        std::vector<vk::VkExtensionProperties> extensionsProperties;
        context.getInstanceInterface().enumerateDeviceExtensionProperties(context.getPhysicalDevice(), nullptr,
                                                                          &propertyCount, nullptr);
        extensionsProperties.resize(propertyCount);
        context.getInstanceInterface().enumerateDeviceExtensionProperties(context.getPhysicalDevice(), nullptr,
                                                                          &propertyCount, extensionsProperties.data());

        for (const auto &extProp : extensionsProperties)
        {
            if (strcmp(extProp.extensionName, "VK_EXT_discard_rectangles") == 0)
            {
                if (extProp.specVersion < 2)
                    TCU_THROW(NotSupportedError, "VK_EXT_discard_rectangles is version 1. Needs version 2 or higher");
            }
        }
    }
    if (m_params.conservativeRasterization)
    {
        context.requireDeviceFunctionality("VK_EXT_conservative_rasterization");
        if (m_params.pipeline && !eds3Features.extendedDynamicState3ConservativeRasterizationMode)
            TCU_THROW(NotSupportedError, "extendedDynamicState3ConservativeRasterizationMode not supported");
    }
    if (m_params.sampleLocations)
    {
        context.requireDeviceFunctionality("VK_EXT_sample_locations");
        if (m_params.sampleLocationsEnable &&
            (context.getSampleLocationsPropertiesEXT().sampleLocationSampleCounts & vk::VK_SAMPLE_COUNT_1_BIT) == 0)
            TCU_THROW(NotSupportedError, "VK_SAMPLE_COUNT_1_BIT not supported in sampleLocationSampleCounts");
    }
    if (m_params.provokingVertex)
    {
        context.requireDeviceFunctionality("VK_EXT_provoking_vertex");
        if (m_params.pipeline && !eds3Features.extendedDynamicState3ProvokingVertexMode)
            TCU_THROW(NotSupportedError, "extendedDynamicState3ProvokingVertexMode not supported");
    }
    if (m_params.lineRasterization)
    {
        if (!context.isDeviceFunctionalitySupported("VK_KHR_line_rasterization") &&
            !context.isDeviceFunctionalitySupported("VK_EXT_line_rasterization"))
            TCU_THROW(NotSupportedError, "VK_KHR_line_rasterization and VK_EXT_line_rasterization are not supported");
        if (!context.getLineRasterizationFeatures().rectangularLines)
            TCU_THROW(NotSupportedError, "rectangularLines not supported");
        if (m_params.pipeline && !eds3Features.extendedDynamicState3LineRasterizationMode)
            TCU_THROW(NotSupportedError, "extendedDynamicState3LineRasterizationMode not supported");
        if (m_params.pipeline && !eds3Features.extendedDynamicState3LineStippleEnable)
            TCU_THROW(NotSupportedError, "extendedDynamicState3LineStippleEnable not supported");
        if (m_params.stippledLineEnable && !context.getLineRasterizationFeatures().stippledRectangularLines)
            TCU_THROW(NotSupportedError, "stippledRectangularLines not supported");
    }
    if (m_params.geomShader)
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_GEOMETRY_SHADER);
    if (m_params.tessShader)
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_TESSELLATION_SHADER);
    if (m_params.meshShader)
    {
        context.requireDeviceFunctionality("VK_EXT_mesh_shader");
        if (!context.getMeshShaderFeaturesEXT().meshShader)
            TCU_THROW(NotSupportedError, "Mesh shaders not supported");
    }
    if (m_params.lines)
    {
        if (m_params.pipeline && !edsFeatures.extendedDynamicState)
            TCU_THROW(NotSupportedError, "extendedDynamicState not supported");
    }
    if (m_params.colorBlendEnable && m_params.pipeline)
    {
        context.requireDeviceFunctionality("VK_EXT_extended_dynamic_state3");
        if (!eds3Features.extendedDynamicState3ColorBlendEnable)
            TCU_THROW(NotSupportedError, "extendedDynamicState3ColorBlendEnable not supported");
    }
    if (m_params.logicOpEnable && m_params.pipeline)
    {
        context.requireDeviceFunctionality("VK_EXT_extended_dynamic_state3");
        if (!eds3Features.extendedDynamicState3LogicOpEnable)
            TCU_THROW(NotSupportedError, "extendedDynamicState3LogicOpEnable not supported");
    }
}

void ShaderObjectStateCase::initPrograms(vk::SourceCollections &programCollection) const
{
    std::stringstream vert;
    std::stringstream geom;
    std::stringstream tesc;
    std::stringstream tese;
    std::stringstream frag;

    vert << "#version 450\n"
         << "layout(binding = 0) buffer Output {\n"
         << "    uint values[8];\n"
         << "} buffer_out;\n\n"
         << "void main() {\n"
         << "    vec2 pos = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1)) - vec2(0.0001f);\n";
    if (m_params.depthClip)
        vert << "    float z = 0.9f;\n";
    else
        vert << "    float z = 0.7f;\n";
    vert << "    if ((gl_VertexIndex & 1) > 0)\n"
         << "        z += 0.2f;\n"
         << "    if ((gl_InstanceIndex & 1) > 0)\n"
         << "        z -= 0.3f;\n"
         << "    gl_Position = vec4(pos - 0.5f, z, 1.0f);\n"
         << "    if (gl_VertexIndex == 0)\n"
         << "        buffer_out.values[0] = 1u;\n"
         << "}\n";

    tesc << "#version 450\n"
         << "layout(vertices = 4) out;\n"
         << "layout(binding = 0) buffer Output {\n"
         << "    uint values[8];\n"
         << "} buffer_out;\n\n"
         << "void main (void)\n"
         << "{\n"
         << "    if (gl_InvocationID == 0) {\n"
         << "        gl_TessLevelInner[0] = 1.0;\n"
         << "        gl_TessLevelInner[1] = 1.0;\n"
         << "        gl_TessLevelOuter[0] = 1.0;\n"
         << "        gl_TessLevelOuter[1] = 1.0;\n"
         << "        gl_TessLevelOuter[2] = 1.0;\n"
         << "        gl_TessLevelOuter[3] = 1.0;\n"
         << "        buffer_out.values[1] = 2u;\n"
         << "    }\n"
         << "    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;\n"
         << "}\n";

    tese << "#version 450\n";
    if (m_params.lines)
        tese << "layout(isolines, equal_spacing) in;\n";
    else
        tese << "layout(quads, equal_spacing) in;\n";
    tese << "layout(binding = 0) buffer Output {\n"
         << "    uint values[8];\n"
         << "} buffer_out;\n\n"
         << "void main (void)\n"
         << "{\n"
         << "    float u = gl_TessCoord.x;\n"
         << "    float v = gl_TessCoord.y;\n"
         << "    float omu = 1.0f - u;\n"
         << "    float omv = 1.0f - v;\n"
         << "    gl_Position = omu * omv * gl_in[0].gl_Position + u * omv * gl_in[2].gl_Position + u * v * "
            "gl_in[3].gl_Position + omu * v * gl_in[1].gl_Position;\n"
         << "    gl_Position.x *= 1.5f;\n"
         << "    if (gl_PrimitiveID == 0u)\n"
         << "        buffer_out.values[2] = 3u;\n"
         << "}\n";

    geom << "#version 450\n";
    if (m_params.lines)
        geom << "layout(lines) in;\n";
    else
        geom << "layout(triangles) in;\n";
    if (m_params.lines)
        geom << "layout(line_strip, max_vertices = 4) out;\n";
    else
        geom << "layout(triangle_strip, max_vertices = 4) out;\n";
    if (m_params.geometryStreams)
        geom << "layout(stream = 0, xfb_buffer = 0, xfb_offset = 0, xfb_stride = 16, location = 0) out vec4 out0;\n";
    geom << "layout(binding = 0) buffer Output {\n"
         << "    uint values[8];\n"
         << "} buffer_out;\n\n"
         << "void main(void)\n"
         << "{\n"
         << "    gl_Position = gl_in[0].gl_Position;\n"
         << "    gl_Position.y *= 1.5f;\n";
    if (m_params.geometryStreams)
        geom << "    out0 = vec4(1.0f);\n"
             << "    EmitStreamVertex(0);\n";
    else
        geom << "    EmitVertex();\n";
    geom << "    gl_Position = gl_in[1].gl_Position;\n"
         << "    gl_Position.y *= 1.5f;\n";
    if (m_params.geometryStreams)
        geom << "    out0 = vec4(2.0f);\n"
             << "    EmitStreamVertex(0);\n";
    else
        geom << "    EmitVertex();\n";
    if (!m_params.lines)
    {
        geom << "    gl_Position = gl_in[2].gl_Position;\n"
             << "    gl_Position.y *= 1.5f;\n";
        if (m_params.geometryStreams)
            geom << "    out0 = vec4(3.0f);\n"
                 << "    EmitStreamVertex(0);\n";
        else
            geom << "    EmitVertex();\n";
    }
    if (m_params.geometryStreams)
        geom << "    EndStreamPrimitive(0);\n";
    else
        geom << "    EndPrimitive();\n";
    geom << "    buffer_out.values[3] = 4u;\n";
    geom << "}\n";

    frag << "#version 450\n"
         << "layout (location=0) out vec4 outColor;\n"
         << "void main() {\n"
         << "    outColor = vec4(0.75f);\n"
         << "}\n";

    programCollection.glslSources.add("vert") << glu::VertexSource(vert.str());
    programCollection.glslSources.add("tesc") << glu::TessellationControlSource(tesc.str());
    programCollection.glslSources.add("tese") << glu::TessellationEvaluationSource(tese.str());
    programCollection.glslSources.add("geom") << glu::GeometrySource(geom.str());
    programCollection.glslSources.add("frag") << glu::FragmentSource(frag.str());

    if (m_params.meshShader)
    {
        std::stringstream mesh;

        mesh << "#version 460\n"
             << "#extension GL_EXT_mesh_shader : require\n"
             << "layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;\n"
             << "layout(max_vertices = 4) out;\n"
             << "layout(max_primitives = 2) out;\n";
        if (m_params.lines)
            mesh << "layout(lines) out;\n";
        else
            mesh << "layout(triangles) out;\n";
        mesh << "layout(binding = 0) buffer Output {\n"
             << "    uint values[8];\n"
             << "} buffer_out;\n\n"
             << "void main() {\n"
             << "    SetMeshOutputsEXT(4u, 2u);\n";
        if (m_params.depthClip)
            mesh << "    float z = 0.9f;\n";
        else
            mesh << "    float z = 0.7f;\n";
        mesh << "    if (gl_GlobalInvocationID.x == 1) z -= 0.3f;\n"
             << "    gl_MeshVerticesEXT[0].gl_Position = vec4(-0.5f, -0.5f, z, 1.0f);\n"
             << "    gl_MeshVerticesEXT[1].gl_Position = vec4(-0.5f, 0.5f, z, 1.0f);\n"
             << "    gl_MeshVerticesEXT[2].gl_Position = vec4(0.5f, -0.5f, z + 0.2f, 1.0f);\n"
             << "    gl_MeshVerticesEXT[3].gl_Position = vec4(0.5f, 0.5f, z + 0.2f, 1.0f);\n";
        if (m_params.lines)
            mesh << "    gl_PrimitiveLineIndicesEXT[0] = uvec2(0u, 2u);\n"
                 << "    gl_PrimitiveLineIndicesEXT[1] = uvec2(1u, 3u);\n";
        else
            mesh << "    gl_PrimitiveTriangleIndicesEXT[0] = uvec3(0u, 1u, 2u);\n"
                 << "    gl_PrimitiveTriangleIndicesEXT[1] = uvec3(1u, 3u, 2u);\n";
        mesh << "    buffer_out.values[4] = 5u;\n"
             << "}\n";

        programCollection.glslSources.add("mesh")
            << glu::MeshSource(mesh.str())
            << vk::ShaderBuildOptions(programCollection.usedVulkanVersion, vk::SPIRV_VERSION_1_4, 0u, true);
    }
}

struct UnusedBuiltinParams
{
    bool linked;
    vk::VkShaderStageFlagBits stage;
    bool builtin;
};

enum TessellationSpacing
{
    EQUAL,
    EVEN,
    ODD,
};

struct TessellationModesParams
{
    uint32_t subdivision;
    TessellationSpacing spacing;
};

class ShaderObjectUnusedBuiltinInstance : public vkt::TestInstance
{
public:
    ShaderObjectUnusedBuiltinInstance(Context &context, const UnusedBuiltinParams &params)
        : vkt::TestInstance(context)
        , m_params(params)
    {
    }
    virtual ~ShaderObjectUnusedBuiltinInstance(void)
    {
    }

    tcu::TestStatus iterate(void) override;

private:
    UnusedBuiltinParams m_params;
};

tcu::TestStatus ShaderObjectUnusedBuiltinInstance::iterate(void)
{
    const vk::VkInstance instance = m_context.getInstance();
    const vk::InstanceDriver instanceDriver(m_context.getPlatformInterface(), instance);
    const vk::DeviceInterface &vk   = m_context.getDeviceInterface();
    const vk::VkDevice device       = m_context.getDevice();
    const vk::VkQueue queue         = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    auto &alloc                     = m_context.getDefaultAllocator();
    tcu::TestLog &log               = m_context.getTestContext().getLog();
    const auto deviceExtensions     = vk::removeUnsupportedShaderObjectExtensions(
        m_context.getInstanceInterface(), m_context.getPhysicalDevice(), m_context.getDeviceExtensions());
    const bool tessellationSupported = m_context.getDeviceFeatures().tessellationShader;
    const bool geometrySupported     = m_context.getDeviceFeatures().geometryShader;
    const bool taskSupported         = m_context.getMeshShaderFeaturesEXT().taskShader;
    const bool meshSupported         = m_context.getMeshShaderFeaturesEXT().meshShader;

    vk::VkFormat colorAttachmentFormat = vk::VK_FORMAT_R8G8B8A8_UNORM;
    const auto subresourceRange        = makeImageSubresourceRange(vk::VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const auto subresourceLayers       = vk::makeImageSubresourceLayers(vk::VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const vk::VkRect2D renderArea      = vk::makeRect2D(0, 0, 32, 32);
    vk::VkExtent3D extent              = {renderArea.extent.width, renderArea.extent.height, 1};

    const vk::VkImageCreateInfo createInfo = {
        vk::VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType            sType
        nullptr,                                 // const void*                pNext
        0u,                                      // VkImageCreateFlags        flags
        vk::VK_IMAGE_TYPE_2D,                    // VkImageType                imageType
        colorAttachmentFormat,                   // VkFormat                    format
        {32, 32, 1},                             // VkExtent3D                extent
        1u,                                      // uint32_t                    mipLevels
        1u,                                      // uint32_t                    arrayLayers
        vk::VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits    samples
        vk::VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling            tiling
        vk::VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT, // VkImageUsageFlags        usage
        vk::VK_SHARING_MODE_EXCLUSIVE, // VkSharingMode            sharingMode
        0,                             // uint32_t                    queueFamilyIndexCount
        nullptr,                       // const uint32_t*            pQueueFamilyIndices
        vk::VK_IMAGE_LAYOUT_UNDEFINED  // VkImageLayout            initialLayout
    };

    de::MovePtr<vk::ImageWithMemory> image = de::MovePtr<vk::ImageWithMemory>(
        new vk::ImageWithMemory(vk, device, alloc, createInfo, vk::MemoryRequirement::Any));
    const auto imageView =
        vk::makeImageView(vk, device, **image, vk::VK_IMAGE_VIEW_TYPE_2D, colorAttachmentFormat, subresourceRange);

    const vk::VkDeviceSize colorOutputBufferSize =
        renderArea.extent.width * renderArea.extent.height * tcu::getPixelSize(vk::mapVkFormat(colorAttachmentFormat));
    de::MovePtr<vk::BufferWithMemory> colorOutputBuffer = de::MovePtr<vk::BufferWithMemory>(new vk::BufferWithMemory(
        vk, device, alloc, makeBufferCreateInfo(colorOutputBufferSize, vk::VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        vk::MemoryRequirement::HostVisible));

    const auto &binaries = m_context.getBinaryCollection();
    vk::VkShaderEXT shaders[5];

    vk::VkShaderCreateInfoEXT shaderCreateInfos[5]{
        vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_VERTEX_BIT, binaries.get("vert"), tessellationSupported,
                                 geometrySupported),
        vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, binaries.get("tesc"),
                                 tessellationSupported, geometrySupported),
        vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, binaries.get("tese"),
                                 tessellationSupported, geometrySupported),
        vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_GEOMETRY_BIT, binaries.get("geom"), tessellationSupported,
                                 geometrySupported),
        vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_FRAGMENT_BIT, binaries.get("frag"), tessellationSupported,
                                 geometrySupported),
    };

    vk.createShadersEXT(device, 5u, shaderCreateInfos, nullptr, shaders);

    if (m_params.linked)
        for (auto &ci : shaderCreateInfos)
            ci.flags |= vk::VK_SHADER_CREATE_LINK_STAGE_BIT_EXT;

    const vk::Move<vk::VkCommandPool> cmdPool(vk::createCommandPool(vk, device, 0u, queueFamilyIndex));
    const vk::Move<vk::VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(vk, device, *cmdPool, vk::VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    vk::beginCommandBuffer(vk, *cmdBuffer);

    vk::VkImageMemoryBarrier preImageBarrier = vk::makeImageMemoryBarrier(
        vk::VK_ACCESS_NONE, vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, vk::VK_IMAGE_LAYOUT_UNDEFINED,
        vk::VK_IMAGE_LAYOUT_GENERAL, **image, subresourceRange);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                          vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, (vk::VkDependencyFlags)0u, 0u, nullptr, 0u,
                          nullptr, 1u, &preImageBarrier);

    const vk::VkClearValue clearValue = vk::makeClearValueColor({0.0f, 0.0f, 0.0f, 0.0f});
    vk::beginRendering(vk, *cmdBuffer, *imageView, renderArea, clearValue, vk::VK_IMAGE_LAYOUT_GENERAL,
                       vk::VK_ATTACHMENT_LOAD_OP_CLEAR);

    vk::bindGraphicsShaders(vk, *cmdBuffer, shaders[0], shaders[1], shaders[2], shaders[3], shaders[4], taskSupported,
                            meshSupported);
    vk::setDefaultShaderObjectDynamicStates(vk, *cmdBuffer, deviceExtensions, vk::VK_PRIMITIVE_TOPOLOGY_PATCH_LIST);

    vk.cmdDraw(*cmdBuffer, 4, 1, 0, 0);

    vk::endRendering(vk, *cmdBuffer);

    vk::VkImageMemoryBarrier postImageBarrier =
        vk::makeImageMemoryBarrier(vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, vk::VK_ACCESS_TRANSFER_READ_BIT,
                                   vk::VK_IMAGE_LAYOUT_GENERAL, vk::VK_IMAGE_LAYOUT_GENERAL, **image, subresourceRange);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          vk::VK_PIPELINE_STAGE_TRANSFER_BIT, (vk::VkDependencyFlags)0u, 0u, nullptr, 0u, nullptr, 1u,
                          &postImageBarrier);

    const vk::VkBufferImageCopy copyRegion = vk::makeBufferImageCopy(extent, subresourceLayers);
    vk.cmdCopyImageToBuffer(*cmdBuffer, **image, vk::VK_IMAGE_LAYOUT_GENERAL, **colorOutputBuffer, 1u, &copyRegion);

    const vk::VkBufferMemoryBarrier copyBufferBarrier = vk::makeBufferMemoryBarrier(
        vk::VK_ACCESS_TRANSFER_WRITE_BIT, vk::VK_ACCESS_HOST_READ_BIT, **colorOutputBuffer, 0u, VK_WHOLE_SIZE);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_TRANSFER_BIT, vk::VK_PIPELINE_STAGE_HOST_BIT,
                          (vk::VkDependencyFlags)0u, 0u, nullptr, 1u, &copyBufferBarrier, 0u, nullptr);

    vk::endCommandBuffer(vk, *cmdBuffer);
    vk::submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    for (uint32_t i = 0u; i < 5u; ++i)
        vk.destroyShaderEXT(device, shaders[i], nullptr);

    invalidateAlloc(vk, device, colorOutputBuffer->getAllocation());

    tcu::ConstPixelBufferAccess resultBuffer = tcu::ConstPixelBufferAccess(
        vk::mapVkFormat(colorAttachmentFormat), renderArea.extent.width, renderArea.extent.height, 1,
        (const void *)colorOutputBuffer->getAllocation().getHostPtr());

    const tcu::Vec4 black  = tcu::Vec4(0.0f, 0.0f, 0.0f, 0.0f);
    const tcu::Vec4 white  = tcu::Vec4(1.0f, 1.0f, 1.0f, 1.0f);
    const uint32_t width   = resultBuffer.getWidth();
    const uint32_t height  = resultBuffer.getHeight();
    const uint32_t xOffset = 4u;
    const uint32_t yOffset = 4u;

    for (uint32_t j = 0; j < height; ++j)
    {
        for (uint32_t i = 0; i < width; ++i)
        {
            const tcu::Vec4 color = resultBuffer.getPixel(i, j).asFloat();
            if (i >= xOffset && i < width - xOffset && j >= yOffset && j < height - yOffset)
            {
                if (color != white)
                {
                    log << tcu::TestLog::Message << "Color at (" << i << ", " << j
                        << ") is expected to be (1.0, 1.0, 1.0, 1.0), but was (" << color << ")"
                        << tcu::TestLog::EndMessage;
                    return tcu::TestStatus::fail("Fail");
                }
            }
            else
            {
                if (color != black)
                {
                    log << tcu::TestLog::Message << "Color at (" << i << ", " << j
                        << ") is expected to be (0.0, 0.0, 0.0, 0.0), but was (" << color << ")"
                        << tcu::TestLog::EndMessage;
                    return tcu::TestStatus::fail("Fail");
                }
            }
        }
    }

    return tcu::TestStatus::pass("Pass");
}

class ShaderObjectUnusedBuiltinCase : public vkt::TestCase
{
public:
    ShaderObjectUnusedBuiltinCase(tcu::TestContext &testCtx, const std::string &name,
                                  const UnusedBuiltinParams &testParams)
        : vkt::TestCase(testCtx, name)
        , m_params(testParams)
    {
    }
    virtual ~ShaderObjectUnusedBuiltinCase(void)
    {
    }

    void checkSupport(vkt::Context &context) const override;
    virtual void initPrograms(vk::SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new ShaderObjectUnusedBuiltinInstance(context, m_params);
    }

private:
    const UnusedBuiltinParams m_params;
};

void ShaderObjectUnusedBuiltinCase::checkSupport(vkt::Context &context) const
{
    context.requireDeviceFunctionality("VK_EXT_shader_object");
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_GEOMETRY_SHADER);
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_TESSELLATION_SHADER);
}

void ShaderObjectUnusedBuiltinCase::initPrograms(vk::SourceCollections &programCollection) const
{
    std::stringstream vert;
    std::stringstream geom;
    std::stringstream tesc;
    std::stringstream tese;
    std::stringstream frag;

    vert << "#version 450\n";
    if (m_params.stage == vk::VK_SHADER_STAGE_VERTEX_BIT && !m_params.builtin)
        vert << "layout(location = 0) out vec4 unused;\n";
    vert << "void main() {\n"
         << "    vec2 pos = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));\n"
         << "    gl_Position = vec4(pos - 0.5f, 0.0f, 1.0f);\n";
    if (m_params.stage == vk::VK_SHADER_STAGE_VERTEX_BIT)
    {
        if (m_params.builtin)
        {
            vert << "    gl_PointSize = 16.0f;\n";
            vert << "    gl_ClipDistance[0] = 2.0f;\n";
        }
        else
        {
            vert << "    unused = vec4(1.0f);\n";
        }
    }
    vert << "}\n";

    tesc << "#version 450\n"
         << "\n"
         << "layout(vertices = 4) out;\n";
    if (m_params.stage == vk::VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT && !m_params.builtin)
        tesc << "layout(location = 0) out vec4 unused[];\n";
    tesc << "\n"
         << "void main (void)\n"
         << "{\n"
         << "    if (gl_InvocationID == 0) {\n"
         << "        gl_TessLevelInner[0] = 1.0;\n"
         << "        gl_TessLevelInner[1] = 1.0;\n"
         << "        gl_TessLevelOuter[0] = 1.0;\n"
         << "        gl_TessLevelOuter[1] = 1.0;\n"
         << "        gl_TessLevelOuter[2] = 1.0;\n"
         << "        gl_TessLevelOuter[3] = 1.0;\n"
         << "    }\n"
         << "    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;\n";
    if (m_params.stage == vk::VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT)
    {
        if (m_params.builtin)
        {
            tesc << "    gl_out[gl_InvocationID].gl_PointSize = 16.0f;\n";
            tesc << "    gl_out[gl_InvocationID].gl_ClipDistance[0] = 2.0f;\n";
        }
        else
        {
            tesc << "    unused[gl_InvocationID] = vec4(1.0f);\n";
        }
    }
    tesc << "}\n";

    tese << "#version 450\n"
         << "\n"
         << "layout(quads, equal_spacing) in;\n";
    if (m_params.stage == vk::VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT && !m_params.builtin)
        tese << "layout(location = 0) out vec4 unused;\n";
    tese << "\n"
         << "void main (void)\n"
         << "{\n"
         << "    float u = gl_TessCoord.x;\n"
         << "    float v = gl_TessCoord.y;\n"
         << "    float omu = 1.0f - u;\n"
         << "    float omv = 1.0f - v;\n"
         << "    gl_Position = omu * omv * gl_in[0].gl_Position + u * omv * gl_in[2].gl_Position + u * v * "
            "gl_in[3].gl_Position + omu * v * gl_in[1].gl_Position;\n"
         << "    gl_Position.x *= 1.5f;\n";
    if (m_params.stage == vk::VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT)
    {
        if (m_params.builtin)
        {
            tese << "    gl_PointSize = 16.0f;\n";
            tese << "    gl_ClipDistance[0] = 2.0f;\n";
        }
        else
        {
            tese << "    unused = vec4(1.0f);\n";
        }
    }
    tese << "}\n";

    geom << "#version 450\n"
         << "layout(triangles) in;\n"
         << "layout(triangle_strip, max_vertices = 4) out;\n";
    if (m_params.stage == vk::VK_SHADER_STAGE_GEOMETRY_BIT && !m_params.builtin)
        geom << "layout(location = 0) out vec4 unused;\n";
    geom << "\n"
         << "void main(void)\n"
         << "{\n"
         << "    gl_Position = gl_in[0].gl_Position;\n"
         << "    gl_Position.y *= 1.5f;\n"
         << "    gl_Position.z = 0.5f;\n"
         << "    EmitVertex();\n"
         << "    gl_Position = gl_in[1].gl_Position;\n"
         << "    gl_Position.y *= 1.5f;\n"
         << "    gl_Position.z = 0.5f;\n"
         << "    EmitVertex();\n"
         << "    gl_Position = gl_in[2].gl_Position;\n"
         << "    gl_Position.y *= 1.5f;\n"
         << "    gl_Position.z = 0.5f;\n"
         << "    EmitVertex();\n"
         << "    EndPrimitive();\n";
    if (m_params.stage == vk::VK_SHADER_STAGE_GEOMETRY_BIT)
    {
        if (m_params.builtin)
            geom << "    gl_PointSize = 16.0f;\n";
        else
            geom << "    unused = vec4(1.0f);\n";
    }
    geom << "}\n";

    frag << "#version 450\n"
         << "layout (location=0) out vec4 outColor;\n"
         << "void main() {\n"
         << "    outColor = vec4(1.0f);\n"
         << "}\n";

    programCollection.glslSources.add("vert") << glu::VertexSource(vert.str());
    programCollection.glslSources.add("tesc") << glu::TessellationControlSource(tesc.str());
    programCollection.glslSources.add("tese") << glu::TessellationEvaluationSource(tese.str());
    programCollection.glslSources.add("geom") << glu::GeometrySource(geom.str());
    programCollection.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

class ShaderObjectTessellationModesInstance : public vkt::TestInstance
{
public:
    ShaderObjectTessellationModesInstance(Context &context, const TessellationModesParams &params)
        : vkt::TestInstance(context)
        , m_params(params)
    {
    }
    virtual ~ShaderObjectTessellationModesInstance(void)
    {
    }

    tcu::TestStatus iterate(void) override;

private:
    TessellationModesParams m_params;
};

tcu::TestStatus ShaderObjectTessellationModesInstance::iterate(void)
{
    const vk::VkInstance instance = m_context.getInstance();
    const vk::InstanceDriver instanceDriver(m_context.getPlatformInterface(), instance);
    const vk::DeviceInterface &vk   = m_context.getDeviceInterface();
    const vk::VkDevice device       = m_context.getDevice();
    const vk::VkQueue queue         = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    auto &alloc                     = m_context.getDefaultAllocator();
    tcu::TestLog &log               = m_context.getTestContext().getLog();
    const auto deviceExtensions     = vk::removeUnsupportedShaderObjectExtensions(
        m_context.getInstanceInterface(), m_context.getPhysicalDevice(), m_context.getDeviceExtensions());
    const bool tessellationSupported = m_context.getDeviceFeatures().tessellationShader;
    const bool geometrySupported     = m_context.getDeviceFeatures().geometryShader;
    const bool taskSupported         = m_context.getMeshShaderFeaturesEXT().taskShader;
    const bool meshSupported         = m_context.getMeshShaderFeaturesEXT().meshShader;

    vk::VkFormat colorAttachmentFormat = vk::VK_FORMAT_R8G8B8A8_UNORM;
    const auto subresourceRange        = makeImageSubresourceRange(vk::VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const auto subresourceLayers       = vk::makeImageSubresourceLayers(vk::VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const vk::VkRect2D renderArea      = vk::makeRect2D(0, 0, 32, 32);
    vk::VkExtent3D extent              = {renderArea.extent.width, renderArea.extent.height, 1};

    const vk::VkImageCreateInfo createInfo = {
        vk::VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType            sType
        nullptr,                                 // const void*                pNext
        0u,                                      // VkImageCreateFlags        flags
        vk::VK_IMAGE_TYPE_2D,                    // VkImageType                imageType
        colorAttachmentFormat,                   // VkFormat                    format
        {32, 32, 1},                             // VkExtent3D                extent
        1u,                                      // uint32_t                    mipLevels
        1u,                                      // uint32_t                    arrayLayers
        vk::VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits    samples
        vk::VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling            tiling
        vk::VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT, // VkImageUsageFlags        usage
        vk::VK_SHARING_MODE_EXCLUSIVE, // VkSharingMode            sharingMode
        0,                             // uint32_t                    queueFamilyIndexCount
        nullptr,                       // const uint32_t*            pQueueFamilyIndices
        vk::VK_IMAGE_LAYOUT_UNDEFINED  // VkImageLayout            initialLayout
    };

    de::MovePtr<vk::ImageWithMemory> image = de::MovePtr<vk::ImageWithMemory>(
        new vk::ImageWithMemory(vk, device, alloc, createInfo, vk::MemoryRequirement::Any));
    const auto imageView =
        vk::makeImageView(vk, device, **image, vk::VK_IMAGE_VIEW_TYPE_2D, colorAttachmentFormat, subresourceRange);

    const vk::VkDeviceSize colorOutputBufferSize =
        renderArea.extent.width * renderArea.extent.height * tcu::getPixelSize(vk::mapVkFormat(colorAttachmentFormat));
    de::MovePtr<vk::BufferWithMemory> colorOutputBuffer = de::MovePtr<vk::BufferWithMemory>(new vk::BufferWithMemory(
        vk, device, alloc, makeBufferCreateInfo(colorOutputBufferSize, vk::VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        vk::MemoryRequirement::HostVisible));

    const auto &binaries = m_context.getBinaryCollection();
    const auto vertShader =
        vk::createShader(vk, device,
                         vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_VERTEX_BIT, binaries.get("vert"),
                                                  tessellationSupported, geometrySupported));
    const auto tescShader =
        vk::createShader(vk, device,
                         vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, binaries.get("tesc"),
                                                  tessellationSupported, geometrySupported));
    const auto teseShader =
        vk::createShader(vk, device,
                         vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, binaries.get("tese"),
                                                  tessellationSupported, geometrySupported));
    const auto fragShader =
        vk::createShader(vk, device,
                         vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_FRAGMENT_BIT, binaries.get("frag"),
                                                  tessellationSupported, geometrySupported));

    const vk::Move<vk::VkCommandPool> cmdPool(vk::createCommandPool(vk, device, 0u, queueFamilyIndex));
    const vk::Move<vk::VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(vk, device, *cmdPool, vk::VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    vk::beginCommandBuffer(vk, *cmdBuffer);

    vk::VkImageMemoryBarrier preImageBarrier = vk::makeImageMemoryBarrier(
        vk::VK_ACCESS_NONE, vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, vk::VK_IMAGE_LAYOUT_UNDEFINED,
        vk::VK_IMAGE_LAYOUT_GENERAL, **image, subresourceRange);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                          vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, (vk::VkDependencyFlags)0u, 0u, nullptr, 0u,
                          nullptr, 1u, &preImageBarrier);

    const vk::VkClearValue clearValue = vk::makeClearValueColor({0.0f, 0.0f, 0.0f, 0.0f});
    vk::beginRendering(vk, *cmdBuffer, *imageView, renderArea, clearValue, vk::VK_IMAGE_LAYOUT_GENERAL,
                       vk::VK_ATTACHMENT_LOAD_OP_CLEAR);

    vk::bindGraphicsShaders(vk, *cmdBuffer, *vertShader, *tescShader, *teseShader, VK_NULL_HANDLE, *fragShader,
                            taskSupported, meshSupported);
    vk::setDefaultShaderObjectDynamicStates(vk, *cmdBuffer, deviceExtensions, vk::VK_PRIMITIVE_TOPOLOGY_PATCH_LIST);

    vk.cmdSetPolygonModeEXT(*cmdBuffer, vk::VK_POLYGON_MODE_LINE);

    vk.cmdDraw(*cmdBuffer, 4, 1, 0, 0);

    vk::endRendering(vk, *cmdBuffer);

    vk::VkImageMemoryBarrier postImageBarrier =
        vk::makeImageMemoryBarrier(vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, vk::VK_ACCESS_TRANSFER_READ_BIT,
                                   vk::VK_IMAGE_LAYOUT_GENERAL, vk::VK_IMAGE_LAYOUT_GENERAL, **image, subresourceRange);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          vk::VK_PIPELINE_STAGE_TRANSFER_BIT, (vk::VkDependencyFlags)0u, 0u, nullptr, 0u, nullptr, 1u,
                          &postImageBarrier);

    const vk::VkBufferImageCopy copyRegion = vk::makeBufferImageCopy(extent, subresourceLayers);
    vk.cmdCopyImageToBuffer(*cmdBuffer, **image, vk::VK_IMAGE_LAYOUT_GENERAL, **colorOutputBuffer, 1u, &copyRegion);

    const vk::VkBufferMemoryBarrier copyBufferBarrier = vk::makeBufferMemoryBarrier(
        vk::VK_ACCESS_TRANSFER_WRITE_BIT, vk::VK_ACCESS_HOST_READ_BIT, **colorOutputBuffer, 0u, VK_WHOLE_SIZE);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_TRANSFER_BIT, vk::VK_PIPELINE_STAGE_HOST_BIT,
                          (vk::VkDependencyFlags)0u, 0u, nullptr, 1u, &copyBufferBarrier, 0u, nullptr);

    vk::endCommandBuffer(vk, *cmdBuffer);
    vk::submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    invalidateAlloc(vk, device, colorOutputBuffer->getAllocation());

    tcu::ConstPixelBufferAccess resultBuffer = tcu::ConstPixelBufferAccess(
        vk::mapVkFormat(colorAttachmentFormat), renderArea.extent.width, renderArea.extent.height, 1,
        (const void *)colorOutputBuffer->getAllocation().getHostPtr());

    const tcu::Vec4 black = tcu::Vec4(0.0f, 0.0f, 0.0f, 0.0f);
    const tcu::Vec4 white = tcu::Vec4(1.0f, 1.0f, 1.0f, 1.0f);
    const uint32_t width  = resultBuffer.getWidth();
    const uint32_t height = resultBuffer.getHeight();

    const bool equal1[17][17] = {
        {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1},
        {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1}, {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1},
        {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1}, {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1},
        {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1},
        {1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1}, {1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1},
        {1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1}, {1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1},
        {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, {1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1},
        {1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, {1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1},
        {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1},
    };

    const bool even1[17][17] = {
        {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {1, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1},
        {1, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 1}, {1, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 1},
        {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 1}, {1, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1},
        {1, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1}, {1, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 0, 0, 0, 0, 0, 1},
        {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 1},
        {1, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 0, 0, 0, 0, 0, 1}, {1, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1},
        {1, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1}, {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 1},
        {1, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 1}, {1, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 1},
        {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1},
    };

    const bool odd2[17][17] = {
        {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 0, 1},
        {1, 0, 1, 1, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1}, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1},
        {1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1}, {1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 1},
        {1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1}, {1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1},
        {1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 1}, {1, 0, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 1, 1},
        {1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 1}, {1, 0, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1},
        {1, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1}, {1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1},
        {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {1, 0, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 1, 1, 1},
        {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1},
    };

    for (uint32_t j = 0; j < height; ++j)
    {
        for (uint32_t i = 0; i < width; ++i)
        {
            const tcu::Vec4 color = resultBuffer.getPixel(i, j).asFloat();

            bool inside = false;
            if (i >= 7 && i < 24 && j >= 7 && j < 24)
            {
                if ((m_params.subdivision == 1 && m_params.spacing == EQUAL) ||
                    (m_params.subdivision == 1 && m_params.spacing == ODD))
                    inside |= equal1[j - 7][i - 7];
                else if ((m_params.subdivision == 1 && m_params.spacing == EVEN) ||
                         (m_params.subdivision == 2 && m_params.spacing == EQUAL) ||
                         (m_params.subdivision == 2 && m_params.spacing == EVEN))
                    inside |= even1[j - 7][i - 7];
                else if (m_params.subdivision == 2 && m_params.spacing == ODD)
                    inside |= odd2[j - 7][i - 7];
            }

            if (inside)
            {
                if (color != white)
                {
                    log << tcu::TestLog::Message << "Color at (" << i << ", " << j
                        << ") is expected to be (1.0, 1.0, 1.0, 1.0), but was (" << color << ")"
                        << tcu::TestLog::EndMessage;
                    return tcu::TestStatus::fail("Fail");
                }
            }
            else
            {
                if (color != black)
                {
                    log << tcu::TestLog::Message << "Color at (" << i << ", " << j
                        << ") is expected to be (0.0, 0.0, 0.0, 0.0), but was (" << color << ")"
                        << tcu::TestLog::EndMessage;
                    return tcu::TestStatus::fail("Fail");
                }
            }
        }
    }

    return tcu::TestStatus::pass("Pass");
}

class ShaderObjectTessellationModesCase : public vkt::TestCase
{
public:
    ShaderObjectTessellationModesCase(tcu::TestContext &testCtx, const std::string &name,
                                      const TessellationModesParams &testParams)
        : vkt::TestCase(testCtx, name)
        , m_params(testParams)
    {
    }
    virtual ~ShaderObjectTessellationModesCase(void)
    {
    }

    void checkSupport(vkt::Context &context) const override;
    virtual void initPrograms(vk::SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new ShaderObjectTessellationModesInstance(context, m_params);
    }

private:
    const TessellationModesParams m_params;
};

void ShaderObjectTessellationModesCase::checkSupport(vkt::Context &context) const
{
    context.requireDeviceFunctionality("VK_EXT_shader_object");
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_TESSELLATION_SHADER);
}

void ShaderObjectTessellationModesCase::initPrograms(vk::SourceCollections &programCollection) const
{
    std::stringstream vert;
    std::stringstream tesc;
    std::stringstream tese;
    std::stringstream frag;

    vert << "#version 450\n"
         << "void main() {\n"
         << "    vec2 pos = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));\n"
         << "    gl_Position = vec4(pos - 0.5f, 0.0f, 1.0f);\n"
         << "}\n";

    tesc << "#version 450\n"
         << "\n"
         << "layout(vertices = 4) out;\n"
         << "\n"
         << "void main (void)\n"
         << "{\n"
         << "    if (gl_InvocationID == 0) {\n";
    if (m_params.subdivision == 1)
        tesc << "    float subdivision = 1.0f;\n";
    else
        tesc << "    float subdivision = 2.0f;\n";
    tesc << "        gl_TessLevelInner[0] = subdivision;\n"
         << "        gl_TessLevelInner[1] = subdivision;\n"
         << "        gl_TessLevelOuter[0] = subdivision;\n"
         << "        gl_TessLevelOuter[1] = subdivision;\n"
         << "        gl_TessLevelOuter[2] = subdivision;\n"
         << "        gl_TessLevelOuter[3] = subdivision;\n"
         << "    }\n"
         << "    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;\n"
         << "}\n";

    tese << "#version 450\n"
         << "\n";
    if (m_params.spacing == EQUAL)
        tese << "layout(quads, equal_spacing) in;\n";
    else if (m_params.spacing == EVEN)
        tese << "layout(quads, fractional_even_spacing) in;\n";
    else
        tese << "layout(quads, fractional_odd_spacing) in;\n";
    tese << "\n"
         << "void main (void)\n"
         << "{\n"
         << "    float u = gl_TessCoord.x;\n"
         << "    float v = gl_TessCoord.y;\n"
         << "    float omu = 1.0f - u;\n"
         << "    float omv = 1.0f - v;\n"
         << "    gl_Position = omu * omv * gl_in[0].gl_Position + u * omv * gl_in[2].gl_Position + u * v * "
            "gl_in[3].gl_Position + omu * v * gl_in[1].gl_Position;\n"
         << "}\n";

    frag << "#version 450\n"
         << "layout (location=0) out vec4 outColor;\n"
         << "void main() {\n"
         << "    outColor = vec4(1.0f);\n"
         << "}\n";
    programCollection.glslSources.add("vert") << glu::VertexSource(vert.str());
    programCollection.glslSources.add("tesc") << glu::TessellationControlSource(tesc.str());
    programCollection.glslSources.add("tese") << glu::TessellationEvaluationSource(tese.str());
    programCollection.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

struct TessPatchNonMatchParams
{
    bool reverse;
};

void tessPatchNonMatchCheckSupport(Context &context, TessPatchNonMatchParams)
{
    context.requireDeviceFunctionality("VK_EXT_shader_object");
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_TESSELLATION_SHADER);
}

void tessPatchNonMatchInitPrograms(vk::SourceCollections &programCollection, TessPatchNonMatchParams)
{
    std::ostringstream vert;
    vert << "#version 460\n"
         << "out gl_PerVertex {\n"
         << "    vec4 gl_Position;\n"
         << "};\n"
         << "void main(void) {\n"
         << "    const float xCoord = float((gl_VertexIndex >> 0) & 1) * 2.0 - 1.0;\n"
         << "    const float yCoord = float((gl_VertexIndex >> 1) & 1) * 2.0 - 1.0;\n"
         << "    gl_Position = vec4(xCoord, yCoord, 0.0, 1.0);\n"
         << "}\n";
    programCollection.glslSources.add("vert") << glu::VertexSource(vert.str());

    std::ostringstream frag;
    frag << "#version 460\n"
         << "layout (location=0) in vec4 inColor;\n"
         << "layout (location=0) out vec4 outColor;\n"
         << "void main(void) {\n"
         << "    outColor = inColor;\n"
         << "}\n";
    programCollection.glslSources.add("frag") << glu::FragmentSource(frag.str());

    const auto pcDecl = "layout (push_constant, std430) uniform PCBlock { vec4 color; } pc;\n";

    for (uint32_t i = 0u; i < 2u; ++i)
    {
        std::string decls;
        std::string assigns;

        if (i == 0u)
        {
            decls   = "layout (location=1) patch out vec4 patchColor;\n";
            assigns = "    patchColor = pc.color;\n";
        }
        else if (i == 1u)
        {
            decls   = "layout (location=0) patch out vec4 foo;\n"
                      "layout (location=1) patch out vec4 patchColor;\n"
                      "layout (location=2) patch out vec4 bar;\n";
            assigns = "    foo        = pc.color.bgra;\n"
                      "    patchColor = pc.color;\n"
                      "    bar        = pc.color.gbra;\n";
        }

        std::ostringstream tesc;
        tesc << "#version 460\n"
             << "#extension GL_EXT_tessellation_shader : require\n"
             << "layout(vertices=4) out;\n"
             << "in gl_PerVertex\n"
             << "{\n"
             << "    vec4 gl_Position;\n"
             << "} gl_in[gl_MaxPatchVertices];\n"
             << "out gl_PerVertex\n"
             << "{\n"
             << "    vec4 gl_Position;\n"
             << "} gl_out[];\n"
             << pcDecl << decls << "void main() {\n"
             << "    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;\n"
             << "    gl_TessLevelOuter[0] = 1.0;\n"
             << "    gl_TessLevelOuter[1] = 1.0;\n"
             << "    gl_TessLevelOuter[2] = 1.0;\n"
             << "    gl_TessLevelOuter[3] = 1.0;\n"
             << "    gl_TessLevelInner[0] = 1.0;\n"
             << "    gl_TessLevelInner[1] = 1.0;\n"
             << assigns << "}\n";

        const auto shaderName = "tesc" + std::to_string(i);
        programCollection.glslSources.add(shaderName) << glu::TessellationControlSource(tesc.str());
    }

    std::ostringstream tese;
    tese << "#version 460\n"
         << "#extension GL_EXT_tessellation_shader : require\n"
         << "layout(quads) in;\n"
         << "in gl_PerVertex {\n"
         << "    vec4 gl_Position;\n"
         << "} gl_in[gl_MaxPatchVertices];\n"
         << "out gl_PerVertex {\n"
         << "    vec4 gl_Position;\n"
         << "};\n"
         << "layout (location=1) patch in vec4 patchColor;\n"
         << "layout (location=0) out vec4 outColor;\n"
         << "void main() {\n"
         << "    outColor = patchColor;\n"
         << "    float u = gl_TessCoord.x;\n"
         << "    float v = gl_TessCoord.y;\n"
         << "    float omu = 1.0f - u;\n"
         << "    float omv = 1.0f - v;\n"
         << "    gl_Position = omu * omv * gl_in[0].gl_Position +\n"
         << "                  u   * omv * gl_in[2].gl_Position +\n"
         << "                  u   * v   * gl_in[3].gl_Position +\n"
         << "                  omu * v   * gl_in[1].gl_Position;\n"
         << "}\n";
    programCollection.glslSources.add("tese") << glu::TessellationEvaluationSource(tese.str());
}

tcu::TestStatus tessPatchNonMatchRun(Context &context, TessPatchNonMatchParams params)
{
    using namespace vk;

    const auto ctx = context.getContextCommonData();
    const tcu::IVec3 extent(1, 1, 1);
    const auto extentVk    = makeExtent3D(extent);
    const auto colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    const auto colorUsage  = (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    const auto colorSRR    = makeDefaultImageSubresourceRange();
    const auto imageType   = VK_IMAGE_TYPE_2D;

    ImageWithBuffer colorBuffer(ctx.vkd, ctx.device, ctx.allocator, extentVk, colorFormat, colorUsage, imageType);

    const auto &binaries = context.getBinaryCollection();

    const auto pcSize         = DE_SIZEOF32(tcu::Vec4);
    const auto pcStages       = static_cast<VkShaderStageFlags>(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT);
    const auto pcRange        = makePushConstantRange(pcStages, 0u, pcSize);
    const auto pipelineLayout = makePipelineLayout(ctx.vkd, ctx.device, VK_NULL_HANDLE, &pcRange);

    const auto vertCreateInfo =
        makeShaderCreateInfo(VK_SHADER_STAGE_VERTEX_BIT, binaries.get("vert"), true, false, nullptr, &pcRange);
    const auto tesc0CreateInfo = makeShaderCreateInfo(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, binaries.get("tesc0"),
                                                      true, false, nullptr, &pcRange);
    const auto tesc1CreateInfo = makeShaderCreateInfo(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, binaries.get("tesc1"),
                                                      true, false, nullptr, &pcRange);
    const auto teseCreateInfo  = makeShaderCreateInfo(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, binaries.get("tese"),
                                                      true, false, nullptr, &pcRange);
    const auto fragCreateInfo =
        makeShaderCreateInfo(VK_SHADER_STAGE_FRAGMENT_BIT, binaries.get("frag"), true, false, nullptr, &pcRange);

    const auto vertShader  = createShader(ctx.vkd, ctx.device, vertCreateInfo);
    const auto tesc0Shader = createShader(ctx.vkd, ctx.device, tesc0CreateInfo);
    const auto tesc1Shader = createShader(ctx.vkd, ctx.device, tesc1CreateInfo);
    const auto teseShader  = createShader(ctx.vkd, ctx.device, teseCreateInfo);
    const auto fragShader  = createShader(ctx.vkd, ctx.device, fragCreateInfo);

    CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    const auto &meshFeatures = context.getMeshShaderFeaturesEXT();
    const bool taskSupport   = static_cast<bool>(meshFeatures.taskShader);
    const bool meshSupport   = static_cast<bool>(meshFeatures.meshShader);

    const tcu::Vec4 clearColor(0.0f, 0.0f, 0.0f, 1.0f);
    const tcu::Vec4 geomColor(0.0f, 0.0f, 1.0f, 1.0f);

    const auto scissor           = makeRect2D(extent);
    const auto clearValue        = makeClearValueColor(clearColor);
    const auto &deviceExtensions = context.getDeviceExtensions();

    std::vector<VkShaderEXT> tescShaders{
        *tesc0Shader,
        *tesc1Shader,
    };
    if (params.reverse)
        std::swap(tescShaders.front(), tescShaders.back());
    const auto secondBindStage = VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT;

    beginCommandBuffer(ctx.vkd, cmdBuffer);
    {
        const auto barrier =
            makeImageMemoryBarrier(0u, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, colorBuffer.getImage(), colorSRR);
        cmdPipelineImageMemoryBarrier(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, &barrier);
    }
    beginRendering(ctx.vkd, cmdBuffer, colorBuffer.getImageView(), scissor, clearValue,
                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ATTACHMENT_LOAD_OP_CLEAR);
    bindGraphicsShaders(ctx.vkd, cmdBuffer, *vertShader, tescShaders.front(), *teseShader, VK_NULL_HANDLE, *fragShader,
                        taskSupport, meshSupport);
    setDefaultShaderObjectDynamicStates(ctx.vkd, cmdBuffer, deviceExtensions, VK_PRIMITIVE_TOPOLOGY_PATCH_LIST, false,
                                        false, 1u, 1u);
    // The first draw is a no-op with the clear color.
    ctx.vkd.cmdPushConstants(cmdBuffer, *pipelineLayout, pcStages, 0u, pcSize, &geomColor);
    ctx.vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
    // The second draw is the good one, with the geometry color.
    ctx.vkd.cmdPushConstants(cmdBuffer, *pipelineLayout, pcStages, 0u, pcSize, &geomColor);
    ctx.vkd.cmdBindShadersEXT(cmdBuffer, 1u, &secondBindStage, &tescShaders.back());
    ctx.vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
    endRendering(ctx.vkd, cmdBuffer);
    copyImageToBuffer(ctx.vkd, cmdBuffer, colorBuffer.getImage(), colorBuffer.getBuffer(), extent.swizzle(0, 1));
    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    const auto tcuFormat = mapVkFormat(colorFormat);
    tcu::TextureLevel refLevel(tcuFormat, extent.x(), extent.y(), extent.z());
    tcu::PixelBufferAccess reference = refLevel.getAccess();
    tcu::clear(reference, geomColor);

    invalidateAlloc(ctx.vkd, ctx.device, colorBuffer.getBufferAllocation());
    tcu::ConstPixelBufferAccess result(tcuFormat, extent, colorBuffer.getBufferAllocation().getHostPtr());

    const tcu::Vec4 threshold(0.0f);
    auto &log = context.getTestContext().getLog();

    if (!tcu::floatThresholdCompare(log, "Result", "", reference, result, threshold, tcu::COMPARE_LOG_ON_ERROR))
        TCU_FAIL("Unexpected results in color buffer; check log for details --");

    return tcu::TestStatus::pass("Pass");
}

class ShaderObjectPushConstInstance : public vkt::TestInstance
{
public:
    ShaderObjectPushConstInstance(Context &context, const uint32_t pushOffset, const uint32_t pushCount,
                                  const bool allBytesInLayout)
        : vkt::TestInstance(context)
        , m_pushOffset(pushOffset)
        , m_pushCount(pushCount)
        , m_allBytesInLayout(allBytesInLayout)
    {
    }
    virtual ~ShaderObjectPushConstInstance(void)
    {
    }

    tcu::TestStatus iterate(void) override;

private:
    const uint32_t m_pushOffset;
    const uint32_t m_pushCount;
    const bool m_allBytesInLayout;
};

tcu::TestStatus ShaderObjectPushConstInstance::iterate(void)
{
    const vk::DeviceInterface &vk   = m_context.getDeviceInterface();
    const vk::VkDevice device       = m_context.getDevice();
    const vk::VkQueue queue         = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    auto &alloc                     = m_context.getDefaultAllocator();
    tcu::TestLog &log               = m_context.getTestContext().getLog();

    const auto &deviceExtensions     = m_context.getDeviceExtensions();
    const bool tessellationSupported = m_context.getDeviceFeatures().tessellationShader;
    const bool geometrySupported     = m_context.getDeviceFeatures().geometryShader;
    const bool taskSupported         = m_context.getMeshShaderFeaturesEXT().taskShader;
    const bool meshSupported         = m_context.getMeshShaderFeaturesEXT().meshShader;

    uint8_t r = 17;
    uint8_t g = 49;
    uint8_t b = 111;
    uint8_t a = 255;

    const uint32_t zero                      = 0;
    const uint32_t inColor                   = a << 24 | b << 16 | g << 8 | r;
    const uint32_t outColor                  = r << 24 | g << 16 | b << 8 | a;
    const vk::VkFormat colorAttachmentFormat = vk::VK_FORMAT_R8G8B8A8_UINT;
    const auto subresourceRange              = vk::makeDefaultImageSubresourceRange();
    const auto subresourceLayers = vk::makeImageSubresourceLayers(vk::VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);

    const tcu::Vec4 clearColor(0.0f, 0.0f, 0.0f, 1.0f);
    const auto clearValue = vk::makeClearValueColor(clearColor);

    const uint32_t offset = sizeof(uint32_t) * m_pushOffset;

    vk::VkPushConstantRange pushConstRange;
    pushConstRange.stageFlags = vk::VK_SHADER_STAGE_FRAGMENT_BIT;
    if (m_allBytesInLayout)
    {
        pushConstRange.offset = 0;
        pushConstRange.size   = m_pushCount * sizeof(uint32_t);
    }
    else
    {
        pushConstRange.offset = offset;
        pushConstRange.size   = sizeof(uint32_t);
    }

    const vk::VkRect2D renderArea = vk::makeRect2D(0, 0, 32, 32);
    const vk::VkExtent3D extent   = vk::makeExtent3D(renderArea.extent.width, renderArea.extent.height, 1);
    const vk::VkDeviceSize colorOutputBufferSize =
        renderArea.extent.width * renderArea.extent.height * tcu::getPixelSize(vk::mapVkFormat(colorAttachmentFormat));

    const vk::VkImageCreateInfo createInfo = {
        vk::VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType            sType
        nullptr,                                 // const void*                pNext
        0u,                                      // VkImageCreateFlags        flags
        vk::VK_IMAGE_TYPE_2D,                    // VkImageType                imageType
        colorAttachmentFormat,                   // VkFormat                    format
        extent,                                  // VkExtent3D                extent
        1u,                                      // uint32_t                    mipLevels
        1u,                                      // uint32_t                    arrayLayers
        vk::VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits    samples
        vk::VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling            tiling
        vk::VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT, // VkImageUsageFlags        usage
        vk::VK_SHARING_MODE_EXCLUSIVE, // VkSharingMode            sharingMode
        0,                             // uint32_t                    queueFamilyIndexCount
        nullptr,                       // const uint32_t*            pQueueFamilyIndices
        vk::VK_IMAGE_LAYOUT_UNDEFINED  // VkImageLayout            initialLayout
    };

    de::MovePtr<vk::ImageWithMemory> image = de::MovePtr<vk::ImageWithMemory>(
        new vk::ImageWithMemory(vk, device, alloc, createInfo, vk::MemoryRequirement::Any));
    const auto imageView =
        vk::makeImageView(vk, device, **image, vk::VK_IMAGE_VIEW_TYPE_2D, colorAttachmentFormat, subresourceRange);
    vk::BufferWithMemory colorOutputBuffer(
        vk, device, alloc, makeBufferCreateInfo(colorOutputBufferSize, vk::VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        vk::MemoryRequirement::HostVisible);

    const auto &binaries = m_context.getBinaryCollection();
    const auto vertShader =
        vk::createShader(vk, device,
                         vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_VERTEX_BIT, binaries.get("vert"),
                                                  tessellationSupported, geometrySupported, nullptr, &pushConstRange));
    const auto fragShader =
        vk::createShader(vk, device,
                         vk::makeShaderCreateInfo(vk::VK_SHADER_STAGE_FRAGMENT_BIT, binaries.get("frag"),
                                                  tessellationSupported, geometrySupported, nullptr, &pushConstRange));

    const auto pipelineLayout = vk::makePipelineLayout(vk, device, 0u, nullptr, 1u, &pushConstRange);

    const vk::Move<vk::VkCommandPool> cmdPool(vk::createCommandPool(vk, device, 0u, queueFamilyIndex));
    const vk::Move<vk::VkCommandBuffer> cmdBuffer(
        vk::allocateCommandBuffer(vk, device, *cmdPool, vk::VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    vk::beginCommandBuffer(vk, *cmdBuffer);

    vk::VkImageMemoryBarrier preImageBarrier = vk::makeImageMemoryBarrier(
        vk::VK_ACCESS_NONE, vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, vk::VK_IMAGE_LAYOUT_UNDEFINED,
        vk::VK_IMAGE_LAYOUT_GENERAL, **image, subresourceRange);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                          vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, (vk::VkDependencyFlags)0u, 0u, nullptr, 0u,
                          nullptr, 1u, &preImageBarrier);

    if (m_allBytesInLayout)
    {
        for (uint32_t i = 0; i < m_pushCount; ++i)
        {
            vk.cmdPushConstants(*cmdBuffer, *pipelineLayout, vk::VK_SHADER_STAGE_FRAGMENT_BIT, i * sizeof(uint32_t),
                                sizeof(uint32_t), &zero);
        }
    }
    vk.cmdPushConstants(*cmdBuffer, *pipelineLayout, vk::VK_SHADER_STAGE_FRAGMENT_BIT, offset, sizeof(uint32_t),
                        &inColor);
    vk::bindGraphicsShaders(vk, *cmdBuffer, *vertShader, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, *fragShader,
                            taskSupported, meshSupported);

    vk::setDefaultShaderObjectDynamicStates(vk, *cmdBuffer, deviceExtensions, vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
                                            false);

    vk::beginRendering(vk, *cmdBuffer, *imageView, renderArea, clearValue, vk::VK_IMAGE_LAYOUT_GENERAL,
                       vk::VK_ATTACHMENT_LOAD_OP_CLEAR);
    vk.cmdDraw(*cmdBuffer, 4u, 1u, 0u, 0u);
    vk::endRendering(vk, *cmdBuffer);

    vk::VkImageMemoryBarrier postImageBarrier =
        vk::makeImageMemoryBarrier(vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, vk::VK_ACCESS_TRANSFER_READ_BIT,
                                   vk::VK_IMAGE_LAYOUT_GENERAL, vk::VK_IMAGE_LAYOUT_GENERAL, **image, subresourceRange);
    vk.cmdPipelineBarrier(*cmdBuffer, vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          vk::VK_PIPELINE_STAGE_TRANSFER_BIT, (vk::VkDependencyFlags)0u, 0u, nullptr, 0u, nullptr, 1u,
                          &postImageBarrier);

    const vk::VkBufferImageCopy copyRegion = vk::makeBufferImageCopy(extent, subresourceLayers);
    vk.cmdCopyImageToBuffer(*cmdBuffer, **image, vk::VK_IMAGE_LAYOUT_GENERAL, *colorOutputBuffer, 1u, &copyRegion);
    vk::endCommandBuffer(vk, *cmdBuffer);
    vk::submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    tcu::ConstPixelBufferAccess result = tcu::ConstPixelBufferAccess(
        vk::mapVkFormat(colorAttachmentFormat), renderArea.extent.width, renderArea.extent.height, 1,
        (const void *)colorOutputBuffer.getAllocation().getHostPtr());

    uint32_t *data = (uint32_t *)result.getDataPtr();

    bool fail = false;
    for (uint32_t i = 0; i < renderArea.extent.width * renderArea.extent.height; ++i)
        fail |= data[i] != outColor;

    if (fail)
    {
        log << tcu::TestLog::Message << "Push constant value mismatch: expected " << outColor << ", got " << *data
            << tcu::TestLog::EndMessage;
        return tcu::TestStatus::fail("Fail");
    }

    return tcu::TestStatus::pass("Pass");
}

class ShaderObjectPushConstCase : public vkt::TestCase
{
public:
    ShaderObjectPushConstCase(tcu::TestContext &testCtx, const std::string &name, const uint32_t pushOffset,
                              const uint32_t pushCount, const bool allBytesInLayout)
        : vkt::TestCase(testCtx, name)
        , m_pushOffset(pushOffset)
        , m_pushCount(pushCount)
        , m_allBytesInLayout(allBytesInLayout)
    {
        DE_ASSERT(pushOffset < pushCount);
    }
    virtual ~ShaderObjectPushConstCase(void)
    {
    }

    void checkSupport(vkt::Context &context) const override;
    virtual void initPrograms(vk::SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new ShaderObjectPushConstInstance(context, m_pushOffset, m_pushCount, m_allBytesInLayout);
    }

private:
    const uint32_t m_pushOffset;
    const uint32_t m_pushCount;
    const uint32_t m_allBytesInLayout;
};

void ShaderObjectPushConstCase::checkSupport(vkt::Context &context) const
{
    context.requireDeviceFunctionality("VK_EXT_shader_object");
    context.requireDeviceFunctionality("VK_KHR_8bit_storage");

    if (!context.get8BitStorageFeatures().storagePushConstant8)
        TCU_THROW(NotSupportedError, "storagePushConstant8 not supported");
}

void ShaderObjectPushConstCase::initPrograms(vk::SourceCollections &programCollection) const
{
    std::stringstream vert;
    std::stringstream frag;

    vert << "#version 450\n"
         << "void main() {\n"
         << "    vec2 pos = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));\n"
         << "    gl_Position = vec4(pos * 2.0f - 1.0f, 0.0f, 1.0f);\n"
         << "}\n";

    frag << "#version 450\n"
         << "#extension GL_EXT_shader_8bit_storage : require\n"
         << "layout(push_constant) uniform PushConsts {\n";
    if (m_allBytesInLayout)
    {
        for (uint32_t i = 0; i < m_pushCount; ++i)
        {
            frag << "    uint8_t r" << i << ";\n"
                 << "    uint8_t g" << i << ";\n"
                 << "    uint8_t b" << i << ";\n"
                 << "    uint8_t a" << i << ";\n";
        }
    }
    else
    {
        frag << "    layout(offset = " << m_pushOffset * sizeof(uint32_t) + 1 << ") uint8_t g" << m_pushOffset << ";\n"
             << "    uint8_t b" << m_pushOffset << ";\n";
    }
    frag << "} pushConst;\n"
         << "layout (location = 0) out uvec4 outColor;\n"
         << "void main() {\n"
         << "    uvec4 color = uvec4(0);\n";
    for (uint32_t i = 0; i < m_pushCount; ++i)
    {
        if (i == m_pushOffset)
        {
            frag << "    color += uvec4(255, pushConst.b" << m_pushOffset << ", pushConst.g" << m_pushOffset
                 << ", 17);\n";
        }
        else if (m_allBytesInLayout)
        {
            frag << "color += uvec4(pushConst.r" << i << ", pushConst.g" << i << ", pushConst.b" << i << ", pushConst.a"
                 << i << ");\n";
        }
    }
    frag << "    outColor = color;\n"
         << "}\n";

    programCollection.glslSources.add("vert") << glu::VertexSource(vert.str());
    programCollection.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

// TEST MECHANISM:
//
// Push constant values must survive binding a different shader object, as long as the push constant ranges of the
// new shader are identical to the old one. Descriptor set layouts may differ: a shader using fewer or more sets is
// still compatible with the sets and push constants bound earlier. An implementation that keeps push constants in
// per-shader locations (e.g. registers or a constant buffer whose position depends on the shader's resource layout)
// must re-emit them when the bound shader changes, even if vkCmdPushConstants is not called again.
//
// - Two set layouts with one storage buffer each:
//     set 0: output buffer, written by every shader.
//     set 1: buffer holding a single zero, read only by shaders created with two set layouts.
// - Shaders A and B copy the push constants into their own slot of the output buffer:
//     layout(push_constant) uniform PC { uint values[N]; } pc;
//     outBuf.data[SLOT * N + i] = pc.values[i] + zero; // zero is 0u or read from set 1
// - Command sequence, with sets and push constants recorded only once:
//     vkCmdBindDescriptorSets(sets 0 and 1);
//     vkCmdPushConstants(values);           // push_before_bind variants
//     vkCmdBindShadersEXT(A);
//     vkCmdPushConstants(values);           // push_after_bind variants
//     dispatch or draw;
//     vkCmdBindShadersEXT(B); dispatch or draw;
//   In graphics variants, A and B are fragment shaders. Each one is bound together with its own vertex shader object,
//   created from the same code with the same set layouts, because graphics shaders bound together must use identical
//   set layouts. They use a 1x1 render area so a single fragment shader invocation writes the slot.
// - Expected: both slots contain the pushed values, 0x1000 * (i + 1) + i, and no slot holds the 0xFFFFFFFF sentinel
//   used to fill the output buffer before the test.
//
// Variants:
// - Stage: compute or graphics (vertex + fragment).
// - Layout change from A to B: same set layouts (1 set each), more sets (1 to 2) or fewer sets (2 to 1).
// - Push constant size: small (4 uints, statically indexed) or large (32 uints, 128 bytes, read in a loop).
//   Implementations may handle small and large blocks differently, e.g. inlined in registers vs. read from memory.
// - Push order: push constants before binding any shader, or after binding A. Implementations may handle a push
//   differently when a shader is already bound, e.g. writing the values directly into the bound shader's locations.
namespace PushConstantsRebind
{

enum class LayoutChange
{
    SAME = 0,
    MORE_SETS,
    FEWER_SETS,
};

constexpr uint32_t kShaderCount = 2u; // Shaders A and B.
constexpr uint32_t kMaxSetCount = 2u; // Set layouts used by the shader with the most sets.
constexpr uint32_t kSentinel    = 0xFFFFFFFFu;

struct Params
{
    LayoutChange layoutChange;
    bool graphics;
    bool largePushConstants;
    bool pushAfterBind; // Push constants after binding shader A instead of before binding any shader.

    uint32_t getValueCount() const
    {
        return (largePushConstants ? 32u : 4u);
    }

    // Number of set layouts used to create shader A (index 0) or B (index 1).
    uint32_t getSetCount(uint32_t shaderIdx) const
    {
        DE_ASSERT(shaderIdx < kShaderCount);
        if (layoutChange == LayoutChange::MORE_SETS)
            return shaderIdx + 1u;
        if (layoutChange == LayoutChange::FEWER_SETS)
            return kMaxSetCount - shaderIdx;
        return 1u;
    }

    vk::VkShaderStageFlags getStages() const
    {
        return (graphics ? static_cast<vk::VkShaderStageFlags>(vk::VK_SHADER_STAGE_VERTEX_BIT |
                                                               vk::VK_SHADER_STAGE_FRAGMENT_BIT) :
                           static_cast<vk::VkShaderStageFlags>(vk::VK_SHADER_STAGE_COMPUTE_BIT));
    }
};

using ParamsPtr = std::shared_ptr<const Params>;

uint32_t getPushValue(uint32_t idx)
{
    return 0x1000u * (idx + 1u) + idx;
}

std::string getShaderName(uint32_t shaderIdx)
{
    return (shaderIdx == 0u ? "a" : "b");
}

void checkSupport(Context &context, ParamsPtr params)
{
    context.requireDeviceFunctionality("VK_EXT_shader_object");

    if (params->graphics)
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_FRAGMENT_STORES_AND_ATOMICS);
}

void initPrograms(vk::SourceCollections &programCollection, ParamsPtr params)
{
    const auto valueCount = params->getValueCount();

    for (uint32_t shaderIdx = 0u; shaderIdx < kShaderCount; ++shaderIdx)
    {
        const bool extraSet = (params->getSetCount(shaderIdx) > 1u);
        const auto base     = shaderIdx * valueCount;
        const auto zero     = (extraSet ? "extraBuf.zero" : "0u");

        std::ostringstream src;
        src << "#version 450\n"
            << (params->graphics ? "" : "layout (local_size_x=1, local_size_y=1, local_size_z=1) in;\n")
            << "layout (push_constant, std430) uniform PCBlock { uint values[" << valueCount << "]; } pc;\n"
            << "layout (set=0, binding=0, std430) buffer OutBlock { uint data[]; } outBuf;\n"
            << (extraSet ? "layout (set=1, binding=0, std430) readonly buffer ExtraBlock { uint zero; } extraBuf;\n" :
                           "")
            << "void main (void) {\n"
            << "    const uint zero = " << zero << ";\n";

        if (params->largePushConstants)
        {
            src << "    for (uint i = 0u; i < " << valueCount << "u; ++i)\n"
                << "        outBuf.data[" << base << "u + i] = pc.values[i] + zero;\n";
        }
        else
        {
            for (uint32_t i = 0u; i < valueCount; ++i)
                src << "    outBuf.data[" << base + i << "] = pc.values[" << i << "] + zero;\n";
        }

        src << "}\n";

        const auto name = getShaderName(shaderIdx);
        if (params->graphics)
            programCollection.glslSources.add(name) << glu::FragmentSource(src.str());
        else
            programCollection.glslSources.add(name) << glu::ComputeSource(src.str());
    }

    if (params->graphics)
    {
        // Full-screen triangle.
        std::ostringstream vert;
        vert << "#version 450\n"
             << "void main (void) {\n"
             << "    const vec2 pos = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));\n"
             << "    gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);\n"
             << "}\n";
        programCollection.glslSources.add("vert") << glu::VertexSource(vert.str());
    }
}

tcu::TestStatus iterate(Context &context, ParamsPtr params)
{
    const auto ctx        = context.getContextCommonData();
    const auto &binaries  = context.getBinaryCollection();
    const auto stages     = params->getStages();
    const auto valueCount = params->getValueCount();
    const auto pcSize     = valueCount * DE_SIZEOF32(uint32_t);
    const auto bindPoint =
        (params->graphics ? vk::VK_PIPELINE_BIND_POINT_GRAPHICS : vk::VK_PIPELINE_BIND_POINT_COMPUTE);
    const auto descType          = vk::VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    const auto tessFeature       = context.getDeviceFeatures().tessellationShader;
    const auto geomFeature       = context.getDeviceFeatures().geometryShader;
    const auto &meshFeatures     = context.getMeshShaderFeaturesEXT();
    const uint32_t outValueCount = kShaderCount * valueCount;

    // Output buffer, filled with the sentinel value.
    const auto outBufferSize = static_cast<vk::VkDeviceSize>(outValueCount * DE_SIZEOF32(uint32_t));
    const auto outBufferInfo = vk::makeBufferCreateInfo(outBufferSize, vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    vk::BufferWithMemory outBuffer(ctx.vkd, ctx.device, ctx.allocator, outBufferInfo, vk::HostIntent::RW);
    {
        auto &alloc = outBuffer.getAllocation();
        const std::vector<uint32_t> sentinels(outValueCount, kSentinel);
        std::memcpy(alloc.getHostPtr(), de::dataOrNull(sentinels), de::dataSize(sentinels));
        vk::flushAlloc(ctx.vkd, ctx.device, alloc);
    }

    // Extra buffer holding a zero, used by shaders with two set layouts.
    const auto extraBufferSize = static_cast<vk::VkDeviceSize>(DE_SIZEOF32(uint32_t));
    const auto extraBufferInfo = vk::makeBufferCreateInfo(extraBufferSize, vk::VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    vk::BufferWithMemory extraBuffer(ctx.vkd, ctx.device, ctx.allocator, extraBufferInfo, vk::HostIntent::W);
    {
        auto &alloc = extraBuffer.getAllocation();
        std::memset(alloc.getHostPtr(), 0, sizeof(uint32_t));
        vk::flushAlloc(ctx.vkd, ctx.device, alloc);
    }

    // Two identical set layouts with one storage buffer each.
    std::vector<vk::Move<vk::VkDescriptorSetLayout>> setLayouts;
    std::vector<vk::VkDescriptorSetLayout> setLayoutHandles;
    for (uint32_t i = 0u; i < kMaxSetCount; ++i)
    {
        vk::DescriptorSetLayoutBuilder builder;
        builder.addSingleBinding(descType, stages);
        setLayouts.emplace_back(builder.build(ctx.vkd, ctx.device));
        setLayoutHandles.push_back(*setLayouts.back());
    }

    vk::DescriptorPoolBuilder poolBuilder;
    poolBuilder.addType(descType, de::sizeU32(setLayoutHandles));
    const auto descriptorPool = poolBuilder.build(
        ctx.vkd, ctx.device, vk::VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, de::sizeU32(setLayoutHandles));

    std::vector<vk::Move<vk::VkDescriptorSet>> descriptorSets;
    std::vector<vk::VkDescriptorSet> descriptorSetHandles;
    for (const auto &setLayout : setLayoutHandles)
    {
        descriptorSets.emplace_back(vk::makeDescriptorSet(ctx.vkd, ctx.device, *descriptorPool, setLayout));
        descriptorSetHandles.push_back(*descriptorSets.back());
    }

    {
        const auto binding         = vk::DescriptorSetUpdateBuilder::Location::binding;
        const auto outBufferDesc   = vk::makeDescriptorBufferInfo(*outBuffer, 0ull, VK_WHOLE_SIZE);
        const auto extraBufferDesc = vk::makeDescriptorBufferInfo(*extraBuffer, 0ull, VK_WHOLE_SIZE);

        vk::DescriptorSetUpdateBuilder updateBuilder;
        updateBuilder.writeSingle(descriptorSetHandles.at(0u), binding(0u), descType, &outBufferDesc);
        updateBuilder.writeSingle(descriptorSetHandles.at(1u), binding(0u), descType, &extraBufferDesc);
        updateBuilder.update(ctx.vkd, ctx.device);
    }

    // The same push constant range is used everywhere. The pipeline layout used to bind sets and push constants is
    // compatible with the set layouts of every shader.
    const auto pcRange        = vk::makePushConstantRange(stages, 0u, pcSize);
    const auto pipelineLayout = vk::makePipelineLayout(ctx.vkd, ctx.device, de::sizeU32(setLayoutHandles),
                                                       de::dataOrNull(setLayoutHandles), 1u, &pcRange);

    const auto mainStage  = (params->graphics ? vk::VK_SHADER_STAGE_FRAGMENT_BIT : vk::VK_SHADER_STAGE_COMPUTE_BIT);
    const auto makeShader = [&](vk::VkShaderStageFlagBits stage, const std::string &name, uint32_t setCount)
    {
        auto createInfo =
            vk::makeShaderCreateInfo(stage, binaries.get(name), tessFeature, geomFeature, nullptr, &pcRange);
        createInfo.setLayoutCount = setCount;
        createInfo.pSetLayouts    = de::dataOrNull(setLayoutHandles);
        return vk::createShader(ctx.vkd, ctx.device, createInfo);
    };

    // Graphics shaders bound together must use identical set layouts, so each fragment shader gets its own vertex
    // shader created from the same code.
    std::vector<vk::Move<vk::VkShaderEXT>> shaders;
    std::vector<vk::Move<vk::VkShaderEXT>> vertShaders;
    for (uint32_t shaderIdx = 0u; shaderIdx < kShaderCount; ++shaderIdx)
    {
        const auto setCount = params->getSetCount(shaderIdx);
        shaders.emplace_back(makeShader(mainStage, getShaderName(shaderIdx), setCount));
        if (params->graphics)
            vertShaders.emplace_back(makeShader(vk::VK_SHADER_STAGE_VERTEX_BIT, "vert", setCount));
    }

    std::vector<uint32_t> pcValues;
    pcValues.reserve(valueCount);
    for (uint32_t i = 0u; i < valueCount; ++i)
        pcValues.push_back(getPushValue(i));

    const vk::CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    vk::beginCommandBuffer(ctx.vkd, cmdBuffer);

    // Sets and push constants are recorded only once. Sets are bound before binding any shader.
    ctx.vkd.cmdBindDescriptorSets(cmdBuffer, bindPoint, *pipelineLayout, 0u, de::sizeU32(descriptorSetHandles),
                                  de::dataOrNull(descriptorSetHandles), 0u, nullptr);

    const auto pushConstants = [&]()
    { ctx.vkd.cmdPushConstants(cmdBuffer, *pipelineLayout, stages, 0u, pcSize, de::dataOrNull(pcValues)); };

    if (!params->pushAfterBind)
        pushConstants();

    if (params->graphics)
    {
        // No attachments: the fragment shaders only write to the output buffer.
        const auto renderArea = vk::makeRect2D(1u, 1u);
        const vk::VkRenderingInfo renderingInfo{
            vk::VK_STRUCTURE_TYPE_RENDERING_INFO, // VkStructureType sType;
            nullptr,                              // const void* pNext;
            0u,                                   // VkRenderingFlags flags;
            renderArea,                           // VkRect2D renderArea;
            1u,                                   // uint32_t layerCount;
            0u,                                   // uint32_t viewMask;
            0u,                                   // uint32_t colorAttachmentCount;
            nullptr,                              // const VkRenderingAttachmentInfo* pColorAttachments;
            nullptr,                              // const VkRenderingAttachmentInfo* pDepthAttachment;
            nullptr,                              // const VkRenderingAttachmentInfo* pStencilAttachment;
        };
        ctx.vkd.cmdBeginRendering(cmdBuffer, &renderingInfo);
        vk::setDefaultShaderObjectDynamicStates(ctx.vkd, cmdBuffer, context.getDeviceExtensions(),
                                                vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false, false,
                                                renderArea.extent.width, renderArea.extent.height);

        vk::bindGraphicsShaders(ctx.vkd, cmdBuffer, *vertShaders.at(0u), VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
                                *shaders.at(0u), meshFeatures.taskShader, meshFeatures.meshShader);
        if (params->pushAfterBind)
            pushConstants();
        ctx.vkd.cmdDraw(cmdBuffer, 3u, 1u, 0u, 0u);

        const vk::VkShaderStageFlagBits stagesB[] = {vk::VK_SHADER_STAGE_VERTEX_BIT, vk::VK_SHADER_STAGE_FRAGMENT_BIT};
        const vk::VkShaderEXT shadersB[]          = {*vertShaders.at(1u), *shaders.at(1u)};
        ctx.vkd.cmdBindShadersEXT(cmdBuffer, DE_LENGTH_OF_ARRAY(stagesB), stagesB, shadersB);
        ctx.vkd.cmdDraw(cmdBuffer, 3u, 1u, 0u, 0u);

        vk::endRendering(ctx.vkd, cmdBuffer);
    }
    else
    {
        vk::bindComputeShader(ctx.vkd, cmdBuffer, *shaders.at(0u));
        if (params->pushAfterBind)
            pushConstants();
        ctx.vkd.cmdDispatch(cmdBuffer, 1u, 1u, 1u);

        vk::bindComputeShader(ctx.vkd, cmdBuffer, *shaders.at(1u));
        ctx.vkd.cmdDispatch(cmdBuffer, 1u, 1u, 1u);
    }

    {
        const auto srcStage =
            (params->graphics ? vk::VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : vk::VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        const auto barrier = vk::makeMemoryBarrier(vk::VK_ACCESS_SHADER_WRITE_BIT, vk::VK_ACCESS_HOST_READ_BIT);
        vk::cmdPipelineMemoryBarrier(ctx.vkd, cmdBuffer, srcStage, vk::VK_PIPELINE_STAGE_HOST_BIT, &barrier);
    }

    vk::endCommandBuffer(ctx.vkd, cmdBuffer);
    vk::submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    auto &outAlloc = outBuffer.getAllocation();
    vk::invalidateAlloc(ctx.vkd, ctx.device, outAlloc);

    std::vector<uint32_t> outValues(outValueCount, 0u);
    std::memcpy(de::dataOrNull(outValues), outAlloc.getHostPtr(), de::dataSize(outValues));

    auto &log = context.getTestContext().getLog();
    bool fail = false;

    for (uint32_t shaderIdx = 0u; shaderIdx < kShaderCount; ++shaderIdx)
        for (uint32_t i = 0u; i < valueCount; ++i)
        {
            const auto expected = pcValues.at(i);
            const auto result   = outValues.at(shaderIdx * valueCount + i);

            if (result != expected)
            {
                fail = true;
                log << tcu::TestLog::Message << "Unexpected value for shader " << getShaderName(shaderIdx)
                    << " at push constant index " << i << ": expected " << tcu::toHex(expected) << " but found "
                    << tcu::toHex(result) << (result == kSentinel ? " (shader did not write it)" : "")
                    << tcu::TestLog::EndMessage;
            }
        }

    if (fail)
        TCU_FAIL("Unexpected push constant values found; check log for details --");

    return tcu::TestStatus::pass("Pass");
}

void createTests(tcu::TestCaseGroup *group)
{
    const struct
    {
        LayoutChange layoutChange;
        const char *name;
    } layoutChanges[] = {
        {LayoutChange::SAME, "same_layout"},
        {LayoutChange::MORE_SETS, "more_sets"},
        {LayoutChange::FEWER_SETS, "fewer_sets"},
    };

    for (const bool graphics : {false, true})
        for (const auto &layoutChange : layoutChanges)
            for (const bool large : {false, true})
                for (const bool pushAfterBind : {false, true})
                {
                    const auto params = std::make_shared<const Params>(
                        Params{layoutChange.layoutChange, graphics, large, pushAfterBind});
                    const auto testName = std::string(graphics ? "graphics" : "compute") + "_" + layoutChange.name +
                                          "_" + (large ? "large" : "small") +
                                          (pushAfterBind ? "_push_after_bind" : "_push_before_bind");
                    addFunctionCaseWithPrograms(group, testName, checkSupport, initPrograms, iterate, params);
                }
}

} // namespace PushConstantsRebind
} // namespace

tcu::TestCaseGroup *createShaderObjectMiscTests(tcu::TestContext &testCtx)
{
    de::MovePtr<tcu::TestCaseGroup> miscGroup(new tcu::TestCaseGroup(testCtx, "misc"));

    const struct
    {
        uint32_t stride;
        const char *name;
    } strideTests[] = {{16, "16"}, {32, "32"}, {48, "48"}, {40, "40"}};

    for (uint32_t i = 0; i < 2; ++i)
    {
        bool blend1 = i == 0;
        de::MovePtr<tcu::TestCaseGroup> blend1Group(new tcu::TestCaseGroup(testCtx, blend1 ? "on" : "off"));
        for (uint32_t j = 0; j < 2; ++j)
        {
            bool blend2 = j == 0;
            de::MovePtr<tcu::TestCaseGroup> blend2Group(new tcu::TestCaseGroup(testCtx, blend2 ? "on" : "off"));
            for (uint32_t k = 0; k < 2; ++k)
            {
                bool vertexInputBefore = k == 0;
                de::MovePtr<tcu::TestCaseGroup> vertexInputBeforeGroup(
                    new tcu::TestCaseGroup(testCtx, vertexInputBefore ? "before" : "after"));
                for (uint32_t l = 0; l < 2; ++l)
                {
                    bool vertexBuffersNullStride = l == 0;
                    de::MovePtr<tcu::TestCaseGroup> vertexBuffersNullStrideGroup(
                        new tcu::TestCaseGroup(testCtx, vertexBuffersNullStride ? "null" : "non_null"));
                    for (const auto &strideTest : strideTests)
                    {
                        de::MovePtr<tcu::TestCaseGroup> strideGroup(new tcu::TestCaseGroup(testCtx, strideTest.name));
                        for (uint32_t m = 0; m < 2; ++m)
                        {
                            bool destroyDescriptorSetLayout = m == 1;
                            std::string destroyName         = destroyDescriptorSetLayout ? "set" : "destroyed";

                            TestParams params;
                            params.blendEnabled[0]            = blend1;
                            params.blendEnabled[1]            = blend2;
                            params.vertexInputBefore          = vertexInputBefore;
                            params.vertexBuffersNullStride    = vertexBuffersNullStride;
                            params.stride                     = strideTest.stride;
                            params.destroyDescriptorSetLayout = destroyDescriptorSetLayout;
                            strideGroup->addChild(new ShaderObjectMiscCase(testCtx, destroyName, params));
                        }
                        vertexBuffersNullStrideGroup->addChild(strideGroup.release());
                    }
                    vertexInputBeforeGroup->addChild(vertexBuffersNullStrideGroup.release());
                }
                blend2Group->addChild(vertexInputBeforeGroup.release());
            }
            blend1Group->addChild(blend2Group.release());
        }
        miscGroup->addChild(blend1Group.release());
    }

    const struct
    {
        bool pipeline;
        const char *name;
    } pipelineTests[] = {
        {false, "shaders"},
        {true, "pipeline"},
    };

    const struct
    {
        bool meshShader;
        bool vertShader;
        bool tessShader;
        bool geomShader;
        bool fragShader;
        const char *name;
    } shadersTests[] = {
        {
            false,
            true,
            false,
            false,
            false,
            "vert",
        },
        {
            false,
            true,
            false,
            false,
            true,
            "vert_frag",
        },
        {
            false,
            true,
            true,
            false,
            true,
            "vert_tess_frag",
        },
        {
            false,
            true,
            false,
            true,
            true,
            "vert_geom_frag",
        },
        {
            false,
            true,
            true,
            true,
            true,
            "vert_tess_geom_frag",
        },
        {
            true,
            false,
            false,
            false,
            true,
            "mesh_frag",
        },
    };

    const struct
    {
        bool alphaToOne;
        const char *name;
    } alphaToOneTests[] = {
        {false, "disabled"},
        {true, "enabled"},
    };

    const struct
    {
        bool depthTestEnable;
        bool depthWriteEnable;
        bool depthBounds;
        bool depthBoundsTestEnable;
        bool depthClamp;
        bool depthClip;
        bool depthClipControl;
        bool depthBiasEnable;
        const char *name;
    } depthTests[]{
        {false, false, false, false, false, false, false, false, "none"},
        {true, true, true, false, false, false, false, false, "bounds_disabled"},
        {true, true, true, true, false, false, false, false, "bounds_enabled"},
        {true, true, false, false, true, false, false, false, "clamp"},
        {true, true, false, false, false, true, false, false, "clip"},
        {true, true, false, false, false, false, true, false, "clip_control"},
        {true, true, false, false, false, false, false, true, "bias"},
        {false, true, false, false, false, false, false, false, "test_disabled_write_enabled"},
    };

    const struct
    {
        bool discardRectangles;
        bool discardRectanglesEnabled;
        const char *name;
    } discardRectanglesTests[] = {
        {false, false, "disabled"},
        {true, false, "enabled"},
        {true, true, "discard"},
    };

    const struct
    {
        bool rasterizationDiscardEnable;
        const char *name;
    } rasterizationDiscardEnableTests[] = {
        {false, "disabled"},
        {true, "enabled"},
    };

    const struct
    {
        bool colorBlendEnable;
        const char *name;
    } colorBlendTests[] = {
        {false, "disabled"},
        {true, "enabled"},
    };

    const struct
    {
        bool lines;
        const char *name;
    } primitiveTests[] = {
        {false, "triangles"},
        {true, "lines"},
    };

    const struct
    {
        bool stencilEnable;
        const char *name;
    } stencilTests[] = {
        {false, "disabled"},
        {true, "enabled"},
    };

    const struct
    {
        bool logicOp;
        bool logicOpEnable;
        const char *name;
    } logicOpTests[] = {
        {false, false, "disabled"},
        {true, false, "enabled"},
        {true, true, "copy"},
    };

    const struct
    {
        bool geometryStreams;
        const char *name;
    } geometryStreamsTests[] = {
        {false, "disabled"},
        {true, "enabled"},
    };

    const struct
    {
        bool provokingVertex;
        const char *name;
    } provokingVertexTests[] = {
        {false, "disabled"},
        {true, "enabled"},
    };

    const struct
    {
        bool sampleLocations;
        bool sampleLocationsEnable;
        const char *name;
    } sampleLocationsTests[] = {
        {false, false, "disabled"},
        {true, false, "enabled"},
        {true, true, "used"},
    };

    const struct
    {
        bool lineRasterization;
        bool stippledLineEnable;
        const char *name;
    } linesTests[] = {
        {false, false, "default"},
        {true, false, "rectangular"},
        {true, true, "rectangular_stippled"},
    };

    const struct
    {
        vk::VkCullModeFlagBits cullMode;
        const char *name;
    } cullTests[] = {
        {vk::VK_CULL_MODE_NONE, "none"},
        {vk::VK_CULL_MODE_FRONT_BIT, "front"},
        {vk::VK_CULL_MODE_BACK_BIT, "back"},
        {vk::VK_CULL_MODE_FRONT_AND_BACK, "front_and_back"},
    };

    const struct
    {
        bool conservativeRasterization;
        bool conservativeRasterizationOverestimate;
        const char *name;
    } conservativeRasterizationTests[] = {
        {false, false, "disabled"},
        {true, false, "enabled"},
        {true, true, "overestimate"},
    };

    const struct
    {
        bool colorWrite;
        bool colorWriteEnable;
        const char *name;
    } colorWriteEnableTests[] = {
        {false, false, "disabled"},
        {true, false, "false"},
        {true, true, "true"},
    };

    de::MovePtr<tcu::TestCaseGroup> stateGroup(new tcu::TestCaseGroup(testCtx, "state"));
    for (const auto &pipelineTest : pipelineTests)
    {
        de::MovePtr<tcu::TestCaseGroup> pipelineGroup(new tcu::TestCaseGroup(testCtx, pipelineTest.name));
        for (const auto shadersTest : shadersTests)
        {
            de::MovePtr<tcu::TestCaseGroup> shadersGroup(new tcu::TestCaseGroup(testCtx, shadersTest.name));

            StateTestParams params;
            params.pipeline   = pipelineTest.pipeline;
            params.meshShader = shadersTest.meshShader;
            params.vertShader = shadersTest.vertShader;
            params.tessShader = shadersTest.tessShader;
            params.geomShader = shadersTest.geomShader;
            params.fragShader = shadersTest.fragShader;
            params.reset();

            de::MovePtr<tcu::TestCaseGroup> alphaToOneGroup(new tcu::TestCaseGroup(testCtx, "alphaToOne"));
            for (const auto &alphaToOneTest : alphaToOneTests)
            {
                params.alphaToOne = alphaToOneTest.alphaToOne;
                alphaToOneGroup->addChild(new ShaderObjectStateCase(testCtx, alphaToOneTest.name, params));
            }
            shadersGroup->addChild(alphaToOneGroup.release());
            params.reset();

            de::MovePtr<tcu::TestCaseGroup> depthGroup(new tcu::TestCaseGroup(testCtx, "depth"));
            for (const auto &depthTest : depthTests)
            {
                params.depthTestEnable       = depthTest.depthTestEnable;
                params.depthBounds           = depthTest.depthBounds;
                params.depthBoundsTestEnable = depthTest.depthBoundsTestEnable;
                params.depthClamp            = depthTest.depthClamp;
                params.depthClip             = depthTest.depthClip;
                params.depthClipControl      = depthTest.depthClipControl;
                params.depthBiasEnable       = depthTest.depthBiasEnable;
                depthGroup->addChild(new ShaderObjectStateCase(testCtx, depthTest.name, params));
            }
            shadersGroup->addChild(depthGroup.release());
            params.reset();

            de::MovePtr<tcu::TestCaseGroup> discardRectanglesGroup(
                new tcu::TestCaseGroup(testCtx, "discard_rectangles"));
            for (const auto &discardRectangles : discardRectanglesTests)
            {
                params.discardRectangles       = discardRectangles.discardRectangles;
                params.discardRectanglesEnable = discardRectangles.discardRectanglesEnabled;
                discardRectanglesGroup->addChild(new ShaderObjectStateCase(testCtx, discardRectangles.name, params));
            }
            shadersGroup->addChild(discardRectanglesGroup.release());
            params.reset();

            de::MovePtr<tcu::TestCaseGroup> rasterizationDiscardEnableGroup(
                new tcu::TestCaseGroup(testCtx, "rasterization_discard"));
            for (const auto &rasterizationDiscardTest : rasterizationDiscardEnableTests)
            {
                params.rasterizerDiscardEnable = rasterizationDiscardTest.rasterizationDiscardEnable;
                rasterizationDiscardEnableGroup->addChild(
                    new ShaderObjectStateCase(testCtx, rasterizationDiscardTest.name, params));
            }
            shadersGroup->addChild(rasterizationDiscardEnableGroup.release());
            params.reset();

            de::MovePtr<tcu::TestCaseGroup> colorBlendGroup(new tcu::TestCaseGroup(testCtx, "color_blend"));
            for (const auto &colorBlendTest : colorBlendTests)
            {
                params.colorBlendEnable = colorBlendTest.colorBlendEnable;
                colorBlendGroup->addChild(new ShaderObjectStateCase(testCtx, colorBlendTest.name, params));
            }
            shadersGroup->addChild(colorBlendGroup.release());
            params.reset();

            de::MovePtr<tcu::TestCaseGroup> primitivesGroup(new tcu::TestCaseGroup(testCtx, "primitives"));
            for (const auto &primitivesTest : primitiveTests)
            {
                params.lines = primitivesTest.lines;
                primitivesGroup->addChild(new ShaderObjectStateCase(testCtx, primitivesTest.name, params));
            }
            shadersGroup->addChild(primitivesGroup.release());
            params.reset();

            de::MovePtr<tcu::TestCaseGroup> stencilGroup(new tcu::TestCaseGroup(testCtx, "stencil"));
            for (const auto &stencilTest : stencilTests)
            {
                params.stencilTestEnable = stencilTest.stencilEnable;
                stencilGroup->addChild(new ShaderObjectStateCase(testCtx, stencilTest.name, params));
            }
            shadersGroup->addChild(stencilGroup.release());
            params.reset();

            de::MovePtr<tcu::TestCaseGroup> logicOpGroup(new tcu::TestCaseGroup(testCtx, "logic_op"));
            for (const auto &logicOpTest : logicOpTests)
            {
                params.logicOp       = logicOpTest.logicOp;
                params.logicOpEnable = logicOpTest.logicOpEnable;
                logicOpGroup->addChild(new ShaderObjectStateCase(testCtx, logicOpTest.name, params));
            }
            shadersGroup->addChild(logicOpGroup.release());
            params.reset();

            if (shadersTest.geomShader)
            {
                de::MovePtr<tcu::TestCaseGroup> geometryStreamsGroup(
                    new tcu::TestCaseGroup(testCtx, "geometry_streams"));
                for (const auto &geometryStreamsTest : geometryStreamsTests)
                {
                    params.geometryStreams = geometryStreamsTest.geometryStreams;
                    geometryStreamsGroup->addChild(
                        new ShaderObjectStateCase(testCtx, geometryStreamsTest.name, params));
                }
                shadersGroup->addChild(geometryStreamsGroup.release());
                params.reset();
            }

            de::MovePtr<tcu::TestCaseGroup> provokingVertexGroup(new tcu::TestCaseGroup(testCtx, "provoking_vertex"));
            for (const auto &provokingVertexTest : provokingVertexTests)
            {
                params.provokingVertex = provokingVertexTest.provokingVertex;
                provokingVertexGroup->addChild(new ShaderObjectStateCase(testCtx, provokingVertexTest.name, params));
            }
            shadersGroup->addChild(provokingVertexGroup.release());
            params.reset();

            de::MovePtr<tcu::TestCaseGroup> sampleLocationsGroup(new tcu::TestCaseGroup(testCtx, "sample_locations"));
            for (const auto &sampleLocationsTest : sampleLocationsTests)
            {
                params.sampleLocations       = sampleLocationsTest.sampleLocations;
                params.sampleLocationsEnable = sampleLocationsTest.sampleLocationsEnable;
                sampleLocationsGroup->addChild(new ShaderObjectStateCase(testCtx, sampleLocationsTest.name, params));
            }
            shadersGroup->addChild(sampleLocationsGroup.release());
            params.reset();

            de::MovePtr<tcu::TestCaseGroup> linesGroup(new tcu::TestCaseGroup(testCtx, "lines"));
            for (const auto &linesTest : linesTests)
            {
                params.lines              = true;
                params.stippledLineEnable = linesTest.stippledLineEnable;
                params.lineRasterization  = linesTest.lineRasterization;
                linesGroup->addChild(new ShaderObjectStateCase(testCtx, linesTest.name, params));

                params.rasterizerDiscardEnable            = true;
                const std::string rasterizer_discard_name = std::string(linesTest.name) + "_rasterizer_discard";
                linesGroup->addChild(new ShaderObjectStateCase(testCtx, rasterizer_discard_name.c_str(), params));

                params.discardRectanglesEnable  = false;
                params.lines                    = false;
                const std::string topology_name = std::string(linesTest.name) + "_topology_triangles";
                linesGroup->addChild(new ShaderObjectStateCase(testCtx, topology_name.c_str(), params));
            }
            shadersGroup->addChild(linesGroup.release());
            params.reset();

            de::MovePtr<tcu::TestCaseGroup> cullGroup(new tcu::TestCaseGroup(testCtx, "cull"));
            for (const auto &cullTest : cullTests)
            {
                params.cullMode = cullTest.cullMode;
                cullGroup->addChild(new ShaderObjectStateCase(testCtx, cullTest.name, params));
            }
            shadersGroup->addChild(cullGroup.release());
            params.reset();

            de::MovePtr<tcu::TestCaseGroup> conservativeRasterizationGroup(
                new tcu::TestCaseGroup(testCtx, "conservative_rasterization"));
            for (const auto &conservativeRasterizationTest : conservativeRasterizationTests)
            {
                params.conservativeRasterization = conservativeRasterizationTest.conservativeRasterization;
                params.conservativeRasterizationOverestimate =
                    conservativeRasterizationTest.conservativeRasterizationOverestimate;
                conservativeRasterizationGroup->addChild(
                    new ShaderObjectStateCase(testCtx, conservativeRasterizationTest.name, params));
            }
            shadersGroup->addChild(conservativeRasterizationGroup.release());
            params.reset();

            de::MovePtr<tcu::TestCaseGroup> colorWriteGroup(new tcu::TestCaseGroup(testCtx, "color_write"));
            for (const auto &colorWriteEnableTest : colorWriteEnableTests)
            {
                params.colorWrite       = colorWriteEnableTest.colorWrite;
                params.colorWriteEnable = colorWriteEnableTest.colorWriteEnable;
                colorWriteGroup->addChild(new ShaderObjectStateCase(testCtx, colorWriteEnableTest.name, params));
            }
            shadersGroup->addChild(colorWriteGroup.release());
            params.reset();

            pipelineGroup->addChild(shadersGroup.release());
        }
        stateGroup->addChild(pipelineGroup.release());
    }
    miscGroup->addChild(stateGroup.release());

    const struct
    {
        bool linked;
        const char *name;
    } linkedTests[] = {
        {false, "unlinked"},
        {true, "linked"},
    };

    const struct
    {
        vk::VkShaderStageFlagBits stage;
        const char *name;
    } shaderStageTests[] = {
        {vk::VK_SHADER_STAGE_VERTEX_BIT, "vert"},
        {vk::VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, "tesc"},
        {vk::VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, "tese"},
        {vk::VK_SHADER_STAGE_GEOMETRY_BIT, "geom"},
    };

    const struct
    {
        bool builtin;
        const char *name;
    } typeTests[] = {
        {false, "output"},
        {true, "builtin"},
    };

    de::MovePtr<tcu::TestCaseGroup> unusedVariableGroup(new tcu::TestCaseGroup(testCtx, "unused_variable"));
    for (const auto &linkedTest : linkedTests)
    {
        de::MovePtr<tcu::TestCaseGroup> linkedGroup(new tcu::TestCaseGroup(testCtx, linkedTest.name));
        for (const auto &typeTest : typeTests)
        {
            de::MovePtr<tcu::TestCaseGroup> typeGroup(new tcu::TestCaseGroup(testCtx, typeTest.name));
            for (const auto &shaderStageTest : shaderStageTests)
            {
                UnusedBuiltinParams params;
                params.linked  = linkedTest.linked;
                params.stage   = shaderStageTest.stage;
                params.builtin = typeTest.builtin;
                typeGroup->addChild(new ShaderObjectUnusedBuiltinCase(testCtx, shaderStageTest.name, params));
            }
            linkedGroup->addChild(typeGroup.release());
        }
        unusedVariableGroup->addChild(linkedGroup.release());
    }
    miscGroup->addChild(unusedVariableGroup.release());

    const struct
    {
        uint32_t subdivision;
        const char *name;
    } subdivisionTests[] = {
        {1, "one"},
        {2, "two"},
    };

    const struct
    {
        TessellationSpacing spacing;
        const char *name;
    } spacingTests[] = {
        {EQUAL, "equal"},
        {EVEN, "even"},
        {ODD, "odd"},
    };

    de::MovePtr<tcu::TestCaseGroup> tessellationModesGroup(new tcu::TestCaseGroup(testCtx, "tessellation_modes"));
    for (const auto &subdivisionTest : subdivisionTests)
    {
        de::MovePtr<tcu::TestCaseGroup> subdivisionGroup(new tcu::TestCaseGroup(testCtx, subdivisionTest.name));

        for (const auto &spacingTest : spacingTests)
        {
            TessellationModesParams params;
            params.subdivision = subdivisionTest.subdivision;
            params.spacing     = spacingTest.spacing;
            subdivisionGroup->addChild(new ShaderObjectTessellationModesCase(testCtx, spacingTest.name, params));
        }
        tessellationModesGroup->addChild(subdivisionGroup.release());
    }
    miscGroup->addChild(tessellationModesGroup.release());

    de::MovePtr<tcu::TestCaseGroup> tessPatchNonMatchGroup(new tcu::TestCaseGroup(testCtx, "tess_patch_non_match"));
    for (const bool reverse : {false, true})
    {
        TessPatchNonMatchParams params{reverse};
        const auto testName = (reverse ? "reverse" : "standard");
        addFunctionCaseWithPrograms(tessPatchNonMatchGroup.get(), testName, tessPatchNonMatchCheckSupport,
                                    tessPatchNonMatchInitPrograms, tessPatchNonMatchRun, params);
    }
    miscGroup->addChild(tessPatchNonMatchGroup.release());

    de::MovePtr<tcu::TestCaseGroup> pushConstGroup(new tcu::TestCaseGroup(testCtx, "push_const"));
    pushConstGroup->addChild(new ShaderObjectPushConstCase(testCtx, "57_64_all", 57, 64, true));
    pushConstGroup->addChild(new ShaderObjectPushConstCase(testCtx, "63_64_all", 63, 64, true));
    pushConstGroup->addChild(new ShaderObjectPushConstCase(testCtx, "17_64", 17, 64, false));
    pushConstGroup->addChild(new ShaderObjectPushConstCase(testCtx, "63_64", 63, 64, false));
    pushConstGroup->addChild(new ShaderObjectPushConstCase(testCtx, "17_37_all", 17, 37, true));
    pushConstGroup->addChild(new ShaderObjectPushConstCase(testCtx, "36_37_all", 36, 37, true));
    pushConstGroup->addChild(new ShaderObjectPushConstCase(testCtx, "17_37", 17, 37, false));
    pushConstGroup->addChild(new ShaderObjectPushConstCase(testCtx, "36_37", 36, 37, false));
    miscGroup->addChild(pushConstGroup.release());

    miscGroup->addChild(createTestGroup2(testCtx, "push_constants_rebind", PushConstantsRebind::createTests));
    miscGroup->addChild(createShaderObjectNonLastStageBuiltinTests(testCtx));

    return miscGroup.release();
}

} // namespace ShaderObject
} // namespace vkt
