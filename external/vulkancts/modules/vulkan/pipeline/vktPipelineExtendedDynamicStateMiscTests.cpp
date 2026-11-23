/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2023 The Khronos Group Inc.
 * Copyright (c) 2023 Valve Corporation.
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
 * \brief Extended dynamic state misc tests
 *//*--------------------------------------------------------------------*/

#include "vktPipelineExtendedDynamicStateMiscTests.hpp"
#include "tcuTextureUtil.hpp"
#include "vkBarrierUtil.hpp"
#include "vktTestCase.hpp"
#include "vktTestCaseUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkObjUtil.hpp"

#include "tcuImageCompare.hpp"

#include "deUniquePtr.hpp"

#include <sstream>
#include <vector>
#include <memory>
#include <utility>
#include <cstring>
#include <typeinfo>

namespace vkt
{
namespace pipeline
{

namespace
{

using namespace vk;

constexpr uint32_t kVertexCount = 4u;

void checkDynamicRasterizationSamplesSupport(Context &context)
{
#ifndef CTS_USES_VULKANSC
    if (!context.getExtendedDynamicState3FeaturesEXT().extendedDynamicState3RasterizationSamples)
        TCU_THROW(NotSupportedError, "extendedDynamicState3RasterizationSamples not supported");
#else
    DE_UNREF(context);
    TCU_THROW(NotSupportedError, "extendedDynamicState3RasterizationSamples not supported");
#endif // CTS_USES_VULKANSC
}

void sampleShadingWithDynamicSampleCountSupport(Context &context, PipelineConstructionType pipelineConstructionType)
{
    checkPipelineConstructionRequirements(context.getInstanceInterface(), context.getPhysicalDevice(),
                                          pipelineConstructionType);
    checkDynamicRasterizationSamplesSupport(context);
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_FRAGMENT_STORES_AND_ATOMICS);
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SAMPLE_RATE_SHADING);
}

void initFullScreenQuadVertexProgram(vk::SourceCollections &programCollection, const char *name)
{
    std::ostringstream vert;
    vert << "#version 460\n"
         << "vec2 positions[" << kVertexCount << "] = vec2[](\n"
         << "    vec2(-1.0, -1.0),\n"
         << "    vec2(-1.0,  1.0),\n"
         << "    vec2( 1.0, -1.0),\n"
         << "    vec2( 1.0,  1.0)\n"
         << ");\n"
         << "void main (void) {\n"
         << "    gl_Position = vec4(positions[gl_VertexIndex % " << kVertexCount << "], 0.0, 1.0);\n"
         << "}\n";
    programCollection.glslSources.add(name) << glu::VertexSource(vert.str());
}

void initBlueAndAtomicCounterFragmentProgram(vk::SourceCollections &programCollection, const char *name)
{
    std::ostringstream frag;
    frag << "#version 460\n"
         << "layout (location=0) out vec4 outColor;\n"
         << "layout (set=0, binding=0) buffer InvocationCounterBlock { uint invocations; } counterBuffer;\n"
         << "void main (void) {\n"
         << "    uint sampleId = gl_SampleID;\n" // Enable sample shading for shader objects by reading gl_SampleID
         << "    atomicAdd(counterBuffer.invocations, 1u);\n"
         << "    outColor = vec4(0.0, 0.0, 1.0, 1.0);\n"
         << "}\n";
    programCollection.glslSources.add(name) << glu::FragmentSource(frag.str());
}

void sampleShadingWithDynamicSampleCountPrograms(vk::SourceCollections &programCollection, PipelineConstructionType)
{
    initFullScreenQuadVertexProgram(programCollection, "vert");
    initBlueAndAtomicCounterFragmentProgram(programCollection, "frag");
}

void verifyValueInRange(uint32_t value, uint32_t minValue, uint32_t maxValue, const char *valueDesc)
{
    if (value < minValue || value > maxValue)
    {
        std::ostringstream msg;
        msg << "Unexpected value found for " << valueDesc << ": " << value << " not in range [" << minValue << ", "
            << maxValue << "]";
        TCU_FAIL(msg.str());
    }
}
/*
 * begin cmdbuf
 * bind pipeline with sample shading disabled
 * call vkCmdSetRasterizationSamplesEXT(samples > 1)
 * draw
 * bind pipeline with sample shading enabled
 * draw
 * sample shading should work for both draws with the expected number of samples
 *
 * Each draw will use one half of the framebuffer, controlled by the viewport and scissor.
 */
tcu::TestStatus sampleShadingWithDynamicSampleCount(Context &context, PipelineConstructionType constructionType)
{
    const auto ctx = context.getContextCommonData();
    const tcu::IVec3 fbExtent(2, 2, 1);
    const auto vkExtent           = makeExtent3D(fbExtent);
    const auto colorFormat        = VK_FORMAT_R8G8B8A8_UNORM;
    const auto colorUsage         = (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    const auto descriptorType     = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    const auto descriptorStages   = VK_SHADER_STAGE_FRAGMENT_BIT;
    const auto kNumDraws          = 2u;
    const auto bindPoint          = VK_PIPELINE_BIND_POINT_GRAPHICS;
    const auto colorSRR           = makeDefaultImageSubresourceRange();
    const auto kMultiSampleCount  = VK_SAMPLE_COUNT_4_BIT;
    const auto kSingleSampleCount = VK_SAMPLE_COUNT_1_BIT;
    const tcu::Vec4 clearColor(0.0f, 0.0f, 0.0f, 0.0f);
    const tcu::Vec4 geomColor(0.0f, 0.0f, 1.0f, 1.0f); // Must match frag shader.
    const auto topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;

    // Color buffers.
    ImageWithBuffer colorBuffer(ctx.vkd, ctx.device, ctx.allocator, vkExtent, colorFormat, colorUsage, VK_IMAGE_TYPE_2D,
                                colorSRR, 1u, kMultiSampleCount);
    ImageWithBuffer resolveBuffer(ctx.vkd, ctx.device, ctx.allocator, vkExtent, colorFormat, colorUsage,
                                  VK_IMAGE_TYPE_2D, colorSRR, 1u, kSingleSampleCount);

    // Counter buffers.
    using BufferPtr = std::unique_ptr<BufferWithMemory>;
    using BufferVec = std::vector<BufferPtr>;

    const auto counterBufferSize = static_cast<VkDeviceSize>(sizeof(uint32_t));
    const auto counterBufferInfo = makeBufferCreateInfo(counterBufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

    BufferVec counterBuffers;

    for (uint32_t drawIdx = 0u; drawIdx < kNumDraws; ++drawIdx)
    {
        BufferPtr counterBuffer(new BufferWithMemory(ctx.vkd, ctx.device, ctx.allocator, counterBufferInfo,
                                                     MemoryRequirement::HostVisible));
        auto &counterBufferAlloc = counterBuffer->getAllocation();
        void *counterBufferPtr   = counterBufferAlloc.getHostPtr();

        std::memset(counterBufferPtr, 0, static_cast<size_t>(counterBufferSize));
        flushAlloc(ctx.vkd, ctx.device, counterBufferAlloc);

        counterBuffers.emplace_back(std::move(counterBuffer));
    }

    // Descriptor set layout, pool and set.
    DescriptorSetLayoutBuilder setLayoutbuilder;
    setLayoutbuilder.addSingleBinding(descriptorType, descriptorStages);
    const auto setLayout = setLayoutbuilder.build(ctx.vkd, ctx.device);

    DescriptorPoolBuilder poolBuilder;
    poolBuilder.addType(descriptorType, kNumDraws);
    const auto descriptorPool =
        poolBuilder.build(ctx.vkd, ctx.device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, kNumDraws);

    using DescriptorSetVec = std::vector<Move<VkDescriptorSet>>;
    DescriptorSetVec descriptorSets;

    for (uint32_t drawIdx = 0u; drawIdx < kNumDraws; ++drawIdx)
    {
        descriptorSets.emplace_back(makeDescriptorSet(ctx.vkd, ctx.device, *descriptorPool, *setLayout));

        DescriptorSetUpdateBuilder updateBuilder;
        const auto counterBufferDescriptorInfo =
            makeDescriptorBufferInfo(counterBuffers.at(drawIdx)->get(), 0ull, counterBufferSize);
        updateBuilder.writeSingle(*descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(0u),
                                  descriptorType, &counterBufferDescriptorInfo);
        updateBuilder.update(ctx.vkd, ctx.device);
    }

    // Render pass and framebuffer.
    const std::vector<VkAttachmentDescription> attachmentDescs{
        // Multisample attachment.
        makeAttachmentDescription(0u, colorFormat, kMultiSampleCount, VK_ATTACHMENT_LOAD_OP_CLEAR,
                                  VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                  VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),

        // Resolve attachment.
        makeAttachmentDescription(0u, colorFormat, kSingleSampleCount, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                  VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                  VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
    };

    const auto colorAttRef   = makeAttachmentReference(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    const auto resolveAttRef = makeAttachmentReference(1u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    const auto subpassDescription =
        makeSubpassDescription(0u, bindPoint, 0u, nullptr, 1u, &colorAttRef, &resolveAttRef, nullptr, 0u, nullptr);

    const VkRenderPassCreateInfo renderPassCreateInfo = {
        VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, // VkStructureType sType;
        nullptr,                                   // const void* pNext;
        0u,                                        // VkRenderPassCreateFlags flags;
        de::sizeU32(attachmentDescs),              // uint32_t attachmentCount;
        de::dataOrNull(attachmentDescs),           // const VkAttachmentDescription* pAttachments;
        1u,                                        // uint32_t subpassCount;
        &subpassDescription,                       // const VkSubpassDescription* pSubpasses;
        0u,                                        // uint32_t dependencyCount;
        nullptr,                                   // const VkSubpassDependency* pDependencies;
    };
    auto renderPass = RenderPassWrapper(constructionType, ctx.vkd, ctx.device, &renderPassCreateInfo);

    const std::vector<VkImage> images{colorBuffer.getImage(), resolveBuffer.getImage()};
    const std::vector<VkImageView> imageViews{colorBuffer.getImageView(), resolveBuffer.getImageView()};
    renderPass.createFramebuffer(ctx.vkd, ctx.device, de::sizeU32(imageViews), de::dataOrNull(images),
                                 de::dataOrNull(imageViews), vkExtent.width, vkExtent.height);

    // Pipelines.
    const auto &binaries   = context.getBinaryCollection();
    const auto &vertModule = ShaderWrapper(ctx.vkd, ctx.device, binaries.get("vert"));
    const auto &fragModule = ShaderWrapper(ctx.vkd, ctx.device, binaries.get("frag"));

    const std::vector<VkDynamicState> dynamicStates{
#ifndef CTS_USES_VULKANSC
        VK_DYNAMIC_STATE_RASTERIZATION_SAMPLES_EXT,
#endif // CTS_USES_VULKANSC
        VK_DYNAMIC_STATE_SCISSOR,
        VK_DYNAMIC_STATE_VIEWPORT,
    };

    const VkPipelineDynamicStateCreateInfo dynamicStateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                              // const void* pNext;
        0u,                                                   // VkPipelineDynamicStateCreateFlags flags;
        de::sizeU32(dynamicStates),                           // uint32_t dynamicStateCount;
        de::dataOrNull(dynamicStates),                        // const VkDynamicState* pDynamicStates;
    };

    const VkPipelineVertexInputStateCreateInfo vertexInputStateCreateInfo = initVulkanStructureConst();

    VkPipelineMultisampleStateCreateInfo multisampleStateCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                  // const void* pNext;
        0u,                                                       // VkPipelineMultisampleStateCreateFlags flags;
        VK_SAMPLE_COUNT_64_BIT,                                   // VkSampleCountFlagBits rasterizationSamples;
        VK_FALSE,                                                 // VkBool32 sampleShadingEnable;
        1.0f,                                                     // float minSampleShading;
        nullptr,                                                  // const VkSampleMask* pSampleMask;
        VK_FALSE,                                                 // VkBool32 alphaToCoverageEnable;
        VK_FALSE,                                                 // VkBool32 alphaToOneEnable;
    };

    const std::vector<VkViewport> staticViewports(1u, makeViewport(0u, 0u));
    const std::vector<VkRect2D> staticScissors(1u, makeRect2D(0u, 0u));
    const PipelineLayoutWrapper pipelineLayout(constructionType, ctx.vkd, ctx.device, *setLayout);
    const auto renderArea     = makeRect2D(fbExtent);
    const int halfWidth       = fbExtent.x() / 2;
    const uint32_t halfWidthU = static_cast<uint32_t>(halfWidth);
    const float halfWidthF    = static_cast<float>(halfWidth);
    const float heightF       = static_cast<float>(vkExtent.height);
    const std::vector<VkRect2D> dynamicScissors{makeRect2D(0, 0, halfWidthU, vkExtent.height),
                                                makeRect2D(halfWidth, 0, halfWidthU, vkExtent.height)};
    const std::vector<VkViewport> dynamicViewports{
        makeViewport(0.0f, 0.0f, halfWidthF, heightF, 0.0f, 1.0f),
        makeViewport(halfWidthF, 0.0f, halfWidthF, heightF, 0.0f, 1.0f),
    };

    using WrapperPtr = std::unique_ptr<GraphicsPipelineWrapper>;
    using WrapperVec = std::vector<WrapperPtr>;

    WrapperVec wrappers;

    for (const auto sampleShadingEnable : {false, true})
    {
        multisampleStateCreateInfo.sampleShadingEnable = sampleShadingEnable;

        WrapperPtr pipelineWrapper(new GraphicsPipelineWrapper(ctx.vki, ctx.vkd, ctx.physicalDevice, ctx.device,
                                                               context.getDeviceExtensions(), constructionType));
        pipelineWrapper->setDefaultTopology(topology)
            .setDefaultRasterizationState()
            .setDefaultColorBlendState()
            .setDynamicState(&dynamicStateInfo)
            .setupVertexInputState(&vertexInputStateCreateInfo)
            .setupPreRasterizationShaderState(staticViewports, staticScissors, pipelineLayout, *renderPass, 0u,
                                              vertModule)
            .setupFragmentShaderState(pipelineLayout, *renderPass, 0u, fragModule, nullptr, &multisampleStateCreateInfo)
            .setupFragmentOutputState(*renderPass, 0u, nullptr, &multisampleStateCreateInfo)
            .setMonolithicPipelineLayout(pipelineLayout)
            .buildPipeline();

        wrappers.emplace_back(std::move(pipelineWrapper));
    }

    CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = cmd.cmdBuffer.get();

    beginCommandBuffer(ctx.vkd, cmdBuffer);
    renderPass.begin(ctx.vkd, cmdBuffer, renderArea, clearColor);
    for (uint32_t drawIdx = 0u; drawIdx < kNumDraws; ++drawIdx)
    {
        wrappers.at(drawIdx)->bind(cmdBuffer);
        if (drawIdx == 0u)
        {
#ifndef CTS_USES_VULKANSC
            ctx.vkd.cmdSetRasterizationSamplesEXT(cmdBuffer, kMultiSampleCount);
#else
            DE_ASSERT(false);
#endif // CTS_USES_VULKANSC
        }
#ifndef CTS_USES_VULKANSC
        if (isConstructionTypeShaderObject(constructionType))
        {
            ctx.vkd.cmdSetScissorWithCount(cmdBuffer, 1u, &dynamicScissors.at(drawIdx));
            ctx.vkd.cmdSetViewportWithCount(cmdBuffer, 1u, &dynamicViewports.at(drawIdx));
        }
        else
#endif // CTS_USES_VULKANSC
        {
            ctx.vkd.cmdSetScissor(cmdBuffer, 0u, 1u, &dynamicScissors.at(drawIdx));
            ctx.vkd.cmdSetViewport(cmdBuffer, 0u, 1u, &dynamicViewports.at(drawIdx));
        }
        ctx.vkd.cmdBindDescriptorSets(cmdBuffer, bindPoint, *pipelineLayout, 0u, 1u, &descriptorSets.at(drawIdx).get(),
                                      0u, nullptr);
        ctx.vkd.cmdDraw(cmdBuffer, kVertexCount, 1u, 0u, 0u);
    }
    renderPass.end(ctx.vkd, cmdBuffer);
    copyImageToBuffer(ctx.vkd, cmdBuffer, resolveBuffer.getImage(), resolveBuffer.getBuffer(), fbExtent.swizzle(0, 1),
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 1u,
                      VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    // Verify resolve buffer and counter buffers.
    auto &log = context.getTestContext().getLog();
    {
        const tcu::Vec4 threshold(0.0f, 0.0f, 0.0f, 0.0f); // Expect exact results.
        const auto tcuFormat           = mapVkFormat(colorFormat);
        const auto &resolveBufferAlloc = resolveBuffer.getBufferAllocation();
        const auto resolveBufferData   = resolveBufferAlloc.getHostPtr();

        invalidateAlloc(ctx.vkd, ctx.device, resolveBufferAlloc);
        const tcu::ConstPixelBufferAccess resultAccess(tcuFormat, fbExtent, resolveBufferData);

        if (!tcu::floatThresholdCompare(log, "Result", "", geomColor, resultAccess, threshold,
                                        tcu::COMPARE_LOG_ON_ERROR))
            return tcu::TestStatus::fail("Unexpected color buffer results -- check log for details");
    }
    {
        std::vector<uint32_t> counterResults(kNumDraws, 0u);
        for (uint32_t drawIdx = 0u; drawIdx < kNumDraws; ++drawIdx)
        {
            const auto &bufferAlloc = counterBuffers.at(drawIdx)->getAllocation();
            invalidateAlloc(ctx.vkd, ctx.device, bufferAlloc);
            std::memcpy(&counterResults.at(drawIdx), bufferAlloc.getHostPtr(), sizeof(counterResults.at(drawIdx)));
            log << tcu::TestLog::Message << "Draw " << drawIdx << ": " << counterResults.at(drawIdx) << " invocations"
                << tcu::TestLog::EndMessage;
        }

        // The first result is run without sample shading enabled, so it can have any value from 1 to 4 invocations per pixel.
        // The second result runs with sample shading enabled, so it must have exactly 4 invocations per pixel.
        const uint32_t minInvs = (vkExtent.width * vkExtent.height) / 2u;
        const uint32_t maxInvs = minInvs * static_cast<uint32_t>(kMultiSampleCount);

        verifyValueInRange(counterResults.at(0u), minInvs, maxInvs, "invocation counter without sample shading");
        verifyValueInRange(counterResults.at(1u), maxInvs, maxInvs, "invocation counter with sample shading");
    }

    return tcu::TestStatus::pass("Pass");
}

#ifndef CTS_USES_VULKANSC
// Test that sample shading is enabled even if the sample count is dynamic and
// the product of minSampleShading and static sample count is not greater than
// 1.
//
// The backstory is that some drivers are known to have or have had an
// optimization where they enable sample shading like:
//
//  if (sampleShadingEnable && minSampleShading * rasterizationSamples > 1.0)
//
// In cases where rasterizationSamples is dynamic and only known at runtime,
// they may not enable sample rate shading. The tests will use a combination of
// minSampleShading and static rasterization sample count such that they're not
// over 1.0, but the dynamic sample count will make the number go over 1.0,
// requiring a minimum known sample count, verified using an atomic counter.

namespace DSS // Dynamic Sample Shading
{

constexpr VkFormat kFormat           = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkImageType kImageType     = VK_IMAGE_TYPE_2D;
constexpr VkImageViewType kViewType  = VK_IMAGE_VIEW_TYPE_2D;
constexpr VkImageTiling kTiling      = VK_IMAGE_TILING_OPTIMAL;
constexpr VkImageUsageFlags kMSUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT; // Multisample. Single sample below.
constexpr VkImageUsageFlags kSSUsage =
    (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
constexpr VkImageUsageFlags kTexUsage = (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);

struct Params
{
    PipelineConstructionType constructionType;
    VkSampleCountFlagBits staticCount;
    VkSampleCountFlagBits dynamicCount;
};

} // namespace DSS

void dynamicSampleShadingPrograms(SourceCollections &dst, DSS::Params)
{
    std::ostringstream vert;
    vert << "#version 460\n"
         << "layout (location=0) in vec4 inPos;\n"
         << "layout (location=1) in vec2 inCoords;\n"
         << "layout (location=0) out vec2 outCoords;\n"
         << "void main (void) {\n"
         << "    gl_Position = inPos;\n"
         << "    outCoords   = inCoords;\n"
         << "}\n";
    dst.glslSources.add("vert") << glu::VertexSource(vert.str());

    // We use a flat-colored texture to avoid direct flat colors in the shader, in case it affects results.
    std::ostringstream frag;
    frag << "#version 460\n"
         << "layout (location=0) out vec4 outColor;\n"
         << "layout (location=0) in vec2 inCoords;\n"
         << "layout (set=0, binding=0) uniform sampler2D tex;\n"
         << "layout (set=0, binding=1, std430) buffer CounterBlock { uint counter; } atomicCounter;\n"
         << "void main (void) {\n"
         << "    outColor = texture(tex, inCoords);\n"
         << "    atomicAdd(atomicCounter.counter, 1u);\n"
         << "}\n";
    dst.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

void dynamicSampleShadingSupport(Context &context, DSS::Params params)
{
    const auto &eds3Features = context.getExtendedDynamicState3FeaturesEXT();
    if (!eds3Features.extendedDynamicState3RasterizationSamples)
        TCU_THROW(NotSupportedError, "extendedDynamicState3RasterizationSamples not supported");

    const auto ctx              = context.getContextCommonData();
    const auto formatProperties = getPhysicalDeviceImageFormatProperties(
        ctx.vki, ctx.physicalDevice, DSS::kFormat, DSS::kImageType, DSS::kTiling, DSS::kMSUsage, 0u);
    const auto expectedCounts = static_cast<VkSampleCountFlags>(params.staticCount | params.dynamicCount);

    if ((formatProperties.sampleCounts & expectedCounts) != expectedCounts)
        TCU_THROW(NotSupportedError, "Sample counts not supported");

    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_FRAGMENT_STORES_AND_ATOMICS);
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SAMPLE_RATE_SHADING);
}

tcu::TestStatus dynamicSampleShadingTest(Context &context, DSS::Params params)
{
    const auto &ctx = context.getContextCommonData();
    const tcu::IVec3 fbExtent(2, 2, 1);
    const auto vkExtent  = makeExtent3D(fbExtent);
    const auto texExtent = makeExtent3D(16u, 16u, 1u);
    const auto tcuFormat = mapVkFormat(DSS::kFormat);
    const tcu::Vec4 clearColor(0.0f, 0.0f, 0.0f, 1.0f);
    const tcu::Vec4 geomColor(0.0f, 0.0f, 1.0f, 1.0f);
    const tcu::Vec4 threshold(0.0f, 0.0f, 0.0f, 0.0f); // When using 0 and 1 only, we expect exact results.
    const auto bindPoint  = VK_PIPELINE_BIND_POINT_GRAPHICS;
    const auto dataStages = VK_SHADER_STAGE_FRAGMENT_BIT;
    const auto colorSRR   = makeDefaultImageSubresourceRange();

    // Multisample color buffer with verification buffer.
    const VkImageCreateInfo msColorBufferCreateInfo = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                             // const void* pNext;
        0u,                                  // VkImageCreateFlags flags;
        DSS::kImageType,                     // VkImageType imageType;
        DSS::kFormat,                        // VkFormat format;
        vkExtent,                            // VkExtent3D extent;
        1u,                                  // uint32_t mipLevels;
        1u,                                  // uint32_t arrayLayers;
        params.dynamicCount,                 // VkSampleCountFlagBits samples;
        DSS::kTiling,                        // VkImageTiling tiling;
        DSS::kMSUsage,                       // VkImageUsageFlags usage;
        VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode sharingMode;
        1u,                                  // uint32_t queueFamilyIndexCount;
        nullptr,                             // const uint32_t* pQueueFamilyIndices;
        VK_IMAGE_LAYOUT_UNDEFINED,           // VkImageLayout initialLayout;
    };
    const auto msColorBuffer =
        ImageWithMemory(ctx.vkd, ctx.device, ctx.allocator, msColorBufferCreateInfo, MemoryRequirement::Any);
    const auto msColorBufferView =
        makeImageView(ctx.vkd, ctx.device, *msColorBuffer, DSS::kViewType, DSS::kFormat, colorSRR);

    // Resolve attachment with verification buffer.
    ImageWithBuffer colorBuffer(ctx.vkd, ctx.device, ctx.allocator, msColorBufferCreateInfo.extent,
                                msColorBufferCreateInfo.format, DSS::kSSUsage, msColorBufferCreateInfo.imageType,
                                colorSRR, msColorBufferCreateInfo.arrayLayers, VK_SAMPLE_COUNT_1_BIT,
                                msColorBufferCreateInfo.tiling);

    // Vertices.
    struct VertexData
    {
        tcu::Vec4 position;
        tcu::Vec2 texCoords;
    };

    const std::vector<VertexData> vertices{
        // Vertex position.                    Texture coordinates.
        {tcu::Vec4(-1.0f, -1.0f, 0.0f, 1.0f), tcu::Vec2(0.0f, 0.0f)},
        {tcu::Vec4(-1.0f, 1.0f, 0.0f, 1.0f), tcu::Vec2(0.0f, 1.0f)},
        {tcu::Vec4(1.0f, -1.0f, 0.0f, 1.0f), tcu::Vec2(1.0f, 0.0f)},
        {tcu::Vec4(1.0f, 1.0f, 0.0f, 1.0f), tcu::Vec2(1.0f, 1.0f)},
    };

    // Vertex buffer
    const auto vbSize = static_cast<VkDeviceSize>(de::dataSize(vertices));
    const auto vbInfo = makeBufferCreateInfo(vbSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    BufferWithMemory vertexBuffer(ctx.vkd, ctx.device, ctx.allocator, vbInfo, MemoryRequirement::HostVisible);
    const auto vbAlloc  = vertexBuffer.getAllocation();
    void *vbData        = vbAlloc.getHostPtr();
    const auto vbOffset = static_cast<VkDeviceSize>(0);

    std::memcpy(vbData, de::dataOrNull(vertices), de::dataSize(vertices));
    flushAlloc(ctx.vkd, ctx.device, vbAlloc);

    // Sampled texture.
    const VkImageCreateInfo textureCreateInfo = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                             // const void* pNext;
        0u,                                  // VkImageCreateFlags flags;
        DSS::kImageType,                     // VkImageType imageType;
        DSS::kFormat,                        // VkFormat format;
        texExtent,                           // VkExtent3D extent;
        1u,                                  // uint32_t mipLevels;
        1u,                                  // uint32_t arrayLayers;
        VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits samples;
        DSS::kTiling,                        // VkImageTiling tiling;
        DSS::kTexUsage,                      // VkImageUsageFlags usage;
        VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode sharingMode;
        1u,                                  // uint32_t queueFamilyIndexCount;
        nullptr,                             // const uint32_t* pQueueFamilyIndices;
        VK_IMAGE_LAYOUT_UNDEFINED,           // VkImageLayout initialLayout;
    };
    const auto texture = ImageWithMemory(ctx.vkd, ctx.device, ctx.allocator, textureCreateInfo, MemoryRequirement::Any);
    const auto textureView =
        makeImageView(ctx.vkd, ctx.device, *texture, DSS::kViewType, textureCreateInfo.format, colorSRR);

    // Sampler.
    const VkSamplerCreateInfo samplerCreateInfo = {
        VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,   // VkStructureType sType;
        nullptr,                                 // const void* pNext;
        0u,                                      // VkSamplerCreateFlags flags;
        VK_FILTER_NEAREST,                       // VkFilter magFilter;
        VK_FILTER_NEAREST,                       // VkFilter minFilter;
        VK_SAMPLER_MIPMAP_MODE_NEAREST,          // VkSamplerMipmapMode mipmapMode;
        VK_SAMPLER_ADDRESS_MODE_REPEAT,          // VkSamplerAddressMode addressModeU;
        VK_SAMPLER_ADDRESS_MODE_REPEAT,          // VkSamplerAddressMode addressModeV;
        VK_SAMPLER_ADDRESS_MODE_REPEAT,          // VkSamplerAddressMode addressModeW;
        0.0f,                                    // float mipLodBias;
        VK_FALSE,                                // VkBool32 anisotropyEnable;
        0.0f,                                    // float maxAnisotropy;
        VK_FALSE,                                // VkBool32 compareEnable;
        VK_COMPARE_OP_NEVER,                     // VkCompareOp compareOp;
        0.0f,                                    // float minLod;
        0.0f,                                    // float maxLod;
        VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, // VkBorderColor borderColor;
        VK_FALSE,                                // VkBool32 unnormalizedCoordinates;
    };
    const auto sampler = createSampler(ctx.vkd, ctx.device, &samplerCreateInfo);

    // Atomic counter buffer.
    const auto dbSize = static_cast<VkDeviceSize>(sizeof(uint32_t));
    const auto dbInfo = makeBufferCreateInfo(dbSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    BufferWithMemory dataBuffer(ctx.vkd, ctx.device, ctx.allocator, dbInfo, MemoryRequirement::HostVisible);
    const auto dbAlloc  = dataBuffer.getAllocation();
    void *dbData        = dbAlloc.getHostPtr();
    const auto dbOffset = static_cast<VkDeviceSize>(0);

    std::memset(dbData, 0, static_cast<size_t>(dbSize));
    flushAlloc(ctx.vkd, ctx.device, dbAlloc);

    // Descriptor pool, set, layout, etc.
    DescriptorPoolBuilder poolBuilder;
    poolBuilder.addType(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    poolBuilder.addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    const auto descriptorPool =
        poolBuilder.build(ctx.vkd, ctx.device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);

    DescriptorSetLayoutBuilder layoutBuilder;
    layoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, dataStages);
    layoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, dataStages);
    const auto setLayout     = layoutBuilder.build(ctx.vkd, ctx.device);
    const auto descriptorSet = makeDescriptorSet(ctx.vkd, ctx.device, *descriptorPool, *setLayout);

    DescriptorSetUpdateBuilder updateBuilder;
    const auto dbDescInfo  = makeDescriptorBufferInfo(dataBuffer.get(), dbOffset, dbSize);
    const auto texDescInfo = makeDescriptorImageInfo(*sampler, *textureView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    updateBuilder.writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                              VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &texDescInfo);
    updateBuilder.writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u),
                              VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &dbDescInfo);
    updateBuilder.update(ctx.vkd, ctx.device);

    const auto pipelineLayout = PipelineLayoutWrapper(params.constructionType, ctx.vkd, ctx.device, *setLayout);

    const std::vector<VkAttachmentDescription> attachmentDescriptions{
        makeAttachmentDescription( // Multisample attachment.
            0u, DSS::kFormat, params.dynamicCount, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
            VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
        makeAttachmentDescription( // Resolve attachment.
            0u, DSS::kFormat, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE,
            VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
    };

    const std::vector<VkAttachmentReference> attachmentReferences{
        makeAttachmentReference(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL), // Multisample.
        makeAttachmentReference(1u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL), // Resolve.
    };

    const auto subpass = makeSubpassDescription(0u, bindPoint, 0u, nullptr, 1u, &attachmentReferences.at(0u),
                                                &attachmentReferences.at(1u), nullptr, 0u, nullptr);

    const VkRenderPassCreateInfo renderPassCreateInfo = {
        VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, // VkStructureType sType;
        nullptr,                                   // const void* pNext;
        0u,                                        // VkRenderPassCreateFlags flags;
        de::sizeU32(attachmentDescriptions),       // uint32_t attachmentCount;
        de::dataOrNull(attachmentDescriptions),    // const VkAttachmentDescription* pAttachments;
        1u,                                        // uint32_t subpassCount;
        &subpass,                                  // const VkSubpassDescription* pSubpasses;
        0u,                                        // uint32_t dependencyCount;
        nullptr,                                   // const VkSubpassDependency* pDependencies;
    };
    auto renderPass = RenderPassWrapper(params.constructionType, ctx.vkd, ctx.device, &renderPassCreateInfo);

    const std::vector<VkImage> fbImages{*msColorBuffer, colorBuffer.getImage()};
    const std::vector<VkImageView> fbImageViews{*msColorBufferView, colorBuffer.getImageView()};
    DE_ASSERT(fbImages.size() == fbImageViews.size());
    renderPass.createFramebuffer(ctx.vkd, ctx.device, de::sizeU32(fbImageViews), de::dataOrNull(fbImages),
                                 de::dataOrNull(fbImageViews), vkExtent.width, vkExtent.height);

    // Modules.
    const auto &binaries  = context.getBinaryCollection();
    const auto vertModule = ShaderWrapper(ctx.vkd, ctx.device, binaries.get("vert"));
    const auto fragModule = ShaderWrapper(ctx.vkd, ctx.device, binaries.get("frag"));

    const std::vector<VkViewport> viewports(1u, makeViewport(vkExtent));
    const std::vector<VkRect2D> scissors(1u, makeRect2D(vkExtent));

    const std::vector<VkDynamicState> dynamicStates{VK_DYNAMIC_STATE_RASTERIZATION_SAMPLES_EXT};

    VkPipelineDynamicStateCreateInfo dynamicStateCreateInfo = initVulkanStructure();
    dynamicStateCreateInfo.dynamicStateCount                = de::sizeU32(dynamicStates);
    dynamicStateCreateInfo.pDynamicStates                   = de::dataOrNull(dynamicStates);

    const std::vector<VkVertexInputBindingDescription> bindingDescriptions{
        makeVertexInputBindingDescription(0u, static_cast<uint32_t>(sizeof(VertexData)), VK_VERTEX_INPUT_RATE_VERTEX),
    };

    const std::vector<VkVertexInputAttributeDescription> attributeDescriptions{
        makeVertexInputAttributeDescription(0u, 0u, vk::VK_FORMAT_R32G32B32A32_SFLOAT,
                                            static_cast<uint32_t>(offsetof(VertexData, position))),
        makeVertexInputAttributeDescription(1u, 0u, vk::VK_FORMAT_R32G32_SFLOAT,
                                            static_cast<uint32_t>(offsetof(VertexData, texCoords))),
    };

    VkPipelineVertexInputStateCreateInfo vertexInputStateCreateInfo = initVulkanStructure();
    vertexInputStateCreateInfo.vertexBindingDescriptionCount        = de::sizeU32(bindingDescriptions);
    vertexInputStateCreateInfo.pVertexBindingDescriptions           = de::dataOrNull(bindingDescriptions);
    vertexInputStateCreateInfo.vertexAttributeDescriptionCount      = de::sizeU32(attributeDescriptions);
    vertexInputStateCreateInfo.pVertexAttributeDescriptions         = de::dataOrNull(attributeDescriptions);

    // This is critical for the test. We need to select a minSampleShading value
    // that results in <= 1.0 when multiplied with the static sample count, but
    // > 1.0 when using the dynamic sample count.
    const auto minSampleShading = 1.0f / static_cast<float>(params.staticCount);

    VkPipelineMultisampleStateCreateInfo multisampleStateCreateInfo = initVulkanStructure();
    multisampleStateCreateInfo.rasterizationSamples                 = params.staticCount;
    multisampleStateCreateInfo.sampleShadingEnable                  = VK_TRUE;
    multisampleStateCreateInfo.minSampleShading                     = minSampleShading;

    GraphicsPipelineWrapper pipeline(ctx.vki, ctx.vkd, ctx.physicalDevice, ctx.device, context.getDeviceExtensions(),
                                     params.constructionType);
    pipeline.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
        .setDefaultRasterizationState()
        .setDefaultColorBlendState()
        .setDynamicState(&dynamicStateCreateInfo)
        .setupVertexInputState(&vertexInputStateCreateInfo)
        .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, *renderPass, 0u, vertModule)
        .setupFragmentShaderState(pipelineLayout, *renderPass, 0u, fragModule, nullptr, &multisampleStateCreateInfo)
        .setupFragmentOutputState(*renderPass, 0u, nullptr, &multisampleStateCreateInfo)
        .setMonolithicPipelineLayout(pipelineLayout)
        .buildPipeline();

    CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    beginCommandBuffer(ctx.vkd, cmdBuffer);

    // Clear texture to the geometry color.
    {
        const auto preClearBarrier = makeImageMemoryBarrier(0u, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, *texture, colorSRR);
        cmdPipelineImageMemoryBarrier(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                      VK_PIPELINE_STAGE_TRANSFER_BIT, &preClearBarrier);
        const auto texClearColor = makeClearValueColor(geomColor);
        ctx.vkd.cmdClearColorImage(cmdBuffer, *texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &texClearColor.color, 1u,
                                   &colorSRR);
        const auto postClearBarrier = makeImageMemoryBarrier(
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, *texture, colorSRR);
        cmdPipelineImageMemoryBarrier(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, &postClearBarrier);
    }

    const auto clearValue = makeClearValueColor(clearColor);
    renderPass.begin(ctx.vkd, cmdBuffer, scissors.at(0u), clearValue);
    ctx.vkd.cmdBindVertexBuffers(cmdBuffer, 0u, 1u, &vertexBuffer.get(), &vbOffset);
    ctx.vkd.cmdBindDescriptorSets(cmdBuffer, bindPoint, *pipelineLayout, 0u, 1u, &descriptorSet.get(), 0u, nullptr);
    pipeline.bind(cmdBuffer);
    ctx.vkd.cmdSetRasterizationSamplesEXT(cmdBuffer, params.dynamicCount);
    ctx.vkd.cmdDraw(cmdBuffer, de::sizeU32(vertices), 1u, 0u, 0u);
    renderPass.end(ctx.vkd, cmdBuffer);
    copyImageToBuffer(ctx.vkd, cmdBuffer, colorBuffer.getImage(), colorBuffer.getBuffer(), fbExtent.swizzle(0, 1),
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 1u,
                      VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    {
        const auto atomicDataBarrier = makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
        cmdPipelineMemoryBarrier(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                                 &atomicDataBarrier);
    }
    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    // Verify color output.
    invalidateAlloc(ctx.vkd, ctx.device, colorBuffer.getBufferAllocation());
    tcu::PixelBufferAccess resultAccess(tcuFormat, fbExtent, colorBuffer.getBufferAllocation().getHostPtr());

    tcu::TextureLevel referenceLevel(tcuFormat, fbExtent.x(), fbExtent.y());
    auto referenceAccess = referenceLevel.getAccess();
    tcu::clear(referenceAccess, geomColor);

    auto &log = context.getTestContext().getLog();
    if (!tcu::floatThresholdCompare(log, "Result", "", referenceAccess, resultAccess, threshold,
                                    tcu::COMPARE_LOG_ON_ERROR))
        return tcu::TestStatus::fail("Unexpected color in result buffer; check log for details");

    // Verify actual sample count.
    const uint32_t minCountPerPixel = static_cast<uint32_t>(minSampleShading * static_cast<float>(params.dynamicCount));
    const uint32_t pixelCount       = vkExtent.width * vkExtent.height;
    const uint32_t minExpectedCount = pixelCount * minCountPerPixel;
    uint32_t resultCount            = 0u;

    invalidateAlloc(ctx.vkd, ctx.device, dbAlloc);
    std::memcpy(&resultCount, dbData, sizeof(resultCount));

    if (resultCount < minExpectedCount)
    {
        std::ostringstream msg;
        msg << "Unexpected fragment shader count: expected at least " << minExpectedCount << " but found "
            << resultCount;
        TCU_FAIL(msg.str());
    }

    return tcu::TestStatus::pass("Pass");
}
#endif // CTS_USES_VULKANSC

namespace VPCountIncrease
{

enum class Scenario
{
    VIEWPORT_2_1_2 = 0,
    SCISSOR_2_1_2,
    VIEWPORT_4_1_4,
    SCISSOR_4_1_4,
    SCISSOR_ZERO_RECT,
    VIEWPORT_AFTER_SET_VIEWPORT,
    SCISSOR_AFTER_SET_SCISSOR,
    VIEWPORT_FROM_DISCARD,
    SCISSOR_FROM_DISCARD,
    VIEWPORT_STATIC_PIPELINE,
    SCISSOR_STATIC_PIPELINE,
    VIEWPORT_STATIC_COUNT_DYNAMIC_STATE,
    SCISSOR_STATIC_COUNT_DYNAMIC_STATE,
};

struct Params
{
    PipelineConstructionType constructionType;
    Scenario scenario;
};

struct PushConstants
{
    tcu::Vec4 color;
    int32_t viewportIndex;
};

uint32_t getRequiredMaxViewports(Scenario scenario)
{
    switch (scenario)
    {
    case Scenario::VIEWPORT_FROM_DISCARD:
    case Scenario::SCISSOR_FROM_DISCARD:
        return 1u;
    case Scenario::VIEWPORT_4_1_4:
    case Scenario::SCISSOR_4_1_4:
        return 4u;
    case Scenario::VIEWPORT_2_1_2:
    case Scenario::SCISSOR_2_1_2:
    case Scenario::SCISSOR_ZERO_RECT:
    case Scenario::VIEWPORT_AFTER_SET_VIEWPORT:
    case Scenario::SCISSOR_AFTER_SET_SCISSOR:
    case Scenario::VIEWPORT_STATIC_PIPELINE:
    case Scenario::SCISSOR_STATIC_PIPELINE:
    case Scenario::VIEWPORT_STATIC_COUNT_DYNAMIC_STATE:
    case Scenario::SCISSOR_STATIC_COUNT_DYNAMIC_STATE:
        return 2u;
    default:
        DE_ASSERT(false);
        return 1u;
    }
}

bool usesWithCountDynamicState(Scenario scenario)
{
    switch (scenario)
    {
    case Scenario::VIEWPORT_STATIC_COUNT_DYNAMIC_STATE:
    case Scenario::SCISSOR_STATIC_COUNT_DYNAMIC_STATE:
        return false;
    default:
        return true;
    }
}

void setViewportWithCount(const DeviceInterface &vkd, VkCommandBuffer cmdBuffer, const std::vector<VkViewport> &vps)
{
#ifndef CTS_USES_VULKANSC
    vkd.cmdSetViewportWithCount(cmdBuffer, de::sizeU32(vps), de::dataOrNull(vps));
#else
    vkd.cmdSetViewportWithCountEXT(cmdBuffer, de::sizeU32(vps), de::dataOrNull(vps));
#endif // CTS_USES_VULKANSC
}

void setScissorWithCount(const DeviceInterface &vkd, VkCommandBuffer cmdBuffer, const std::vector<VkRect2D> &scs)
{
#ifndef CTS_USES_VULKANSC
    vkd.cmdSetScissorWithCount(cmdBuffer, de::sizeU32(scs), de::dataOrNull(scs));
#else
    vkd.cmdSetScissorWithCountEXT(cmdBuffer, de::sizeU32(scs), de::dataOrNull(scs));
#endif // CTS_USES_VULKANSC
}

void fillRect(const tcu::PixelBufferAccess &access, const VkRect2D &rect, const tcu::Vec4 &color)
{
    const int endX = rect.offset.x + static_cast<int>(rect.extent.width);
    const int endY = rect.offset.y + static_cast<int>(rect.extent.height);

    for (int y = rect.offset.y; y < endY; ++y)
        for (int x = rect.offset.x; x < endX; ++x)
            access.setPixel(color, x, y);
}

void checkViewportScissorCountIncreaseSupport(Context &context, Params params)
{
    checkPipelineConstructionRequirements(context.getInstanceInterface(), context.getPhysicalDevice(),
                                          params.constructionType);

    if (usesWithCountDynamicState(params.scenario) &&
        !context.getExtendedDynamicStateFeaturesEXT().extendedDynamicState)
        TCU_THROW(NotSupportedError, "extendedDynamicState is not supported");

    const uint32_t requiredViewports = getRequiredMaxViewports(params.scenario);
    if (requiredViewports > 1u)
    {
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_MULTI_VIEWPORT);
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_GEOMETRY_SHADER);

        if (context.getDeviceProperties().limits.maxViewports < requiredViewports)
            TCU_THROW(NotSupportedError, "Insufficient maxViewports limit");
    }
}

void initViewportScissorCountIncreasePrograms(SourceCollections &programCollection, Params params)
{
    initFullScreenQuadVertexProgram(programCollection, "vert");

    if (getRequiredMaxViewports(params.scenario) > 1u)
    {
        std::ostringstream geom;
        geom << "#version 460\n"
             << "layout (triangles) in;\n"
             << "layout (triangle_strip, max_vertices = 3) out;\n"
             << "layout (push_constant) uniform PushConstants {\n"
             << "    layout (offset = 0) vec4 color;\n"
             << "    layout (offset = 16) int viewportIndex;\n"
             << "} pc;\n"
             << "void main (void) {\n"
             << "    for (int i = 0; i < 3; ++i) {\n"
             << "        gl_Position = gl_in[i].gl_Position;\n"
             << "        gl_ViewportIndex = pc.viewportIndex;\n"
             << "        EmitVertex();\n"
             << "    }\n"
             << "    EndPrimitive();\n"
             << "}\n";
        programCollection.glslSources.add("geom") << glu::GeometrySource(geom.str());
    }

    std::ostringstream frag;
    frag << "#version 460\n"
         << "layout (location = 0) out vec4 outColor;\n"
         << "layout (push_constant) uniform PushConstants {\n"
         << "    layout (offset = 0) vec4 color;\n"
         << "    layout (offset = 16) int viewportIndex;\n"
         << "} pc;\n"
         << "void main (void) {\n"
         << "    outColor = pc.color;\n"
         << "}\n";
    programCollection.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

tcu::TestStatus viewportScissorCountIncreaseTest(Context &context, Params params)
{
    const auto &ctx               = context.getContextCommonData();
    const bool useMultiViewport   = (getRequiredMaxViewports(params.scenario) > 1u);
    const VkFormat colorFormat    = VK_FORMAT_R8G8B8A8_UNORM;
    const auto tcuFormat          = mapVkFormat(colorFormat);
    const VkImageUsageFlags usage = (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    const auto colorSRR           = makeDefaultImageSubresourceRange();
    const tcu::IVec3 fbExtent(16, 16, 1);
    const auto vkExtent   = makeExtent3D(fbExtent);
    const auto renderArea = makeRect2D(fbExtent);

    const tcu::Vec4 kBlack(0.0f, 0.0f, 0.0f, 1.0f);
    const tcu::Vec4 kRed(1.0f, 0.0f, 0.0f, 1.0f);
    const tcu::Vec4 kGreen(0.0f, 1.0f, 0.0f, 1.0f);
    const tcu::Vec4 kBlue(0.0f, 0.0f, 1.0f, 1.0f);
    const tcu::Vec4 kYellow(1.0f, 1.0f, 0.0f, 1.0f);
    const tcu::Vec4 kCyan(0.0f, 1.0f, 1.0f, 1.0f);
    const tcu::Vec4 kMagenta(1.0f, 0.0f, 1.0f, 1.0f);
    const tcu::Vec4 threshold(0.0f, 0.0f, 0.0f, 0.0f);

    const VkViewport vpFull    = makeViewport(0.0f, 0.0f, 16.0f, 16.0f, 0.0f, 1.0f);
    const VkViewport vpLeft    = makeViewport(0.0f, 0.0f, 8.0f, 16.0f, 0.0f, 1.0f);
    const VkViewport vpRight   = makeViewport(8.0f, 0.0f, 8.0f, 16.0f, 0.0f, 1.0f);
    const VkViewport vpTopLeft = makeViewport(0.0f, 0.0f, 8.0f, 8.0f, 0.0f, 1.0f);

    const std::vector<VkViewport> vpQ{
        makeViewport(0.0f, 0.0f, 8.0f, 8.0f, 0.0f, 1.0f),
        makeViewport(8.0f, 0.0f, 8.0f, 8.0f, 0.0f, 1.0f),
        makeViewport(0.0f, 8.0f, 8.0f, 8.0f, 0.0f, 1.0f),
        makeViewport(8.0f, 8.0f, 8.0f, 8.0f, 0.0f, 1.0f),
    };
    const std::vector<VkViewport> vpSmallQ{
        makeViewport(0.0f, 0.0f, 4.0f, 4.0f, 0.0f, 1.0f),
        makeViewport(8.0f, 0.0f, 4.0f, 4.0f, 0.0f, 1.0f),
        makeViewport(0.0f, 8.0f, 4.0f, 4.0f, 0.0f, 1.0f),
        makeViewport(8.0f, 8.0f, 4.0f, 4.0f, 0.0f, 1.0f),
    };

    const VkRect2D scFull        = makeRect2D(0, 0, 16u, 16u);
    const VkRect2D scLeft        = makeRect2D(0, 0, 8u, 16u);
    const VkRect2D scRight       = makeRect2D(8, 0, 8u, 16u);
    const VkRect2D scTopRight    = makeRect2D(8, 0, 8u, 8u);
    const VkRect2D scBottomRight = makeRect2D(8, 8, 8u, 8u);
    const VkRect2D scZero        = makeRect2D(0, 0, 0u, 0u);

    const std::vector<VkRect2D> scQ{
        makeRect2D(0, 0, 8u, 8u),
        makeRect2D(8, 0, 8u, 8u),
        makeRect2D(0, 8, 8u, 8u),
        makeRect2D(8, 8, 8u, 8u),
    };
    const std::vector<VkRect2D> scInnerQ{
        makeRect2D(2, 2, 4u, 4u),
        makeRect2D(10, 2, 4u, 4u),
        makeRect2D(2, 10, 4u, 4u),
        makeRect2D(10, 10, 4u, 4u),
    };

    ImageWithBuffer colorBuffer(ctx.vkd, ctx.device, ctx.allocator, vkExtent, colorFormat, usage, VK_IMAGE_TYPE_2D,
                                colorSRR, 1u, VK_SAMPLE_COUNT_1_BIT);

    RenderPassWrapper renderPass(params.constructionType, ctx.vkd, ctx.device, colorFormat);
    renderPass.createFramebuffer(ctx.vkd, ctx.device, colorBuffer.getImage(), colorBuffer.getImageView(),
                                 vkExtent.width, vkExtent.height);

    const VkShaderStageFlags pushStages =
        useMultiViewport ? (VK_SHADER_STAGE_GEOMETRY_BIT | VK_SHADER_STAGE_FRAGMENT_BIT) : VK_SHADER_STAGE_FRAGMENT_BIT;
    const VkPushConstantRange pushConstantRange = {
        pushStages,                                   // VkShaderStageFlags stageFlags;
        0u,                                           // uint32_t offset;
        static_cast<uint32_t>(sizeof(PushConstants)), // uint32_t size;
    };
    const PipelineLayoutWrapper pipelineLayout(params.constructionType, ctx.vkd, ctx.device, 0u, nullptr, 1u,
                                               &pushConstantRange);

    const auto &binaries        = context.getBinaryCollection();
    const ShaderWrapper vertMod = ShaderWrapper(ctx.vkd, ctx.device, binaries.get("vert"));
    const ShaderWrapper geomMod =
        useMultiViewport ? ShaderWrapper(ctx.vkd, ctx.device, binaries.get("geom")) : ShaderWrapper();
    const ShaderWrapper fragMod = ShaderWrapper(ctx.vkd, ctx.device, binaries.get("frag"));

    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructureConst();

    const auto makePipeline = [&](const std::vector<VkDynamicState> &dynStates, const std::vector<VkViewport> &vps,
                                  const std::vector<VkRect2D> &scs, bool rasterizerDiscard = false)
    {
        std::unique_ptr<GraphicsPipelineWrapper> pipe(new GraphicsPipelineWrapper(
            ctx.vki, ctx.vkd, ctx.physicalDevice, ctx.device, context.getDeviceExtensions(), params.constructionType));

        VkPipelineDynamicStateCreateInfo dynStateInfo = initVulkanStructure();
        dynStateInfo.dynamicStateCount                = de::sizeU32(dynStates);
        dynStateInfo.pDynamicStates                   = de::dataOrNull(dynStates);

        pipe->setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
            .setDefaultRasterizationState()
            .setDefaultMultisampleState()
            .setDefaultColorBlendState();

        if (!dynStates.empty())
            pipe->setDynamicState(&dynStateInfo);

        if (rasterizerDiscard)
        {
            pipe->setDefaultRasterizerDiscardEnable(true).disableViewportState(true);
        }
        else
        {
            if (vps.empty())
                pipe->setDefaultViewportsCount(0u);
            if (scs.empty())
                pipe->setDefaultScissorsCount(0u);
        }

        const ShaderWrapper activeFrag = rasterizerDiscard ? ShaderWrapper() : fragMod;

        pipe->setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(vps, scs, pipelineLayout, *renderPass, 0u, vertMod, nullptr,
                                              ShaderWrapper(), ShaderWrapper(), geomMod)
            .setupFragmentShaderState(pipelineLayout, *renderPass, 0u, activeFrag)
            .setupFragmentOutputState(*renderPass, 0u)
            .setMonolithicPipelineLayout(pipelineLayout)
            .buildPipeline();

        return pipe;
    };

    const std::vector<VkDynamicState> withCountDynStates{
        VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT_EXT,
        VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT_EXT,
    };
    const std::vector<VkDynamicState> classicDynStates{
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
    };

    std::unique_ptr<GraphicsPipelineWrapper> pipeWithCount;
    if (usesWithCountDynamicState(params.scenario))
        pipeWithCount = makePipeline(withCountDynStates, {}, {});

    std::unique_ptr<GraphicsPipelineWrapper> pipeDyn1;
    std::unique_ptr<GraphicsPipelineWrapper> pipeDyn2;
    std::unique_ptr<GraphicsPipelineWrapper> pipeDiscard;
    std::unique_ptr<GraphicsPipelineWrapper> pipeStatic1;
    std::unique_ptr<GraphicsPipelineWrapper> pipeStatic2;

    switch (params.scenario)
    {
    case Scenario::VIEWPORT_AFTER_SET_VIEWPORT:
    case Scenario::SCISSOR_AFTER_SET_SCISSOR:
        pipeDyn1 = makePipeline(classicDynStates, {vpFull}, {scFull});
        break;
    case Scenario::VIEWPORT_FROM_DISCARD:
    case Scenario::SCISSOR_FROM_DISCARD:
        pipeDiscard = makePipeline({}, {}, {}, true);
        break;
    case Scenario::VIEWPORT_STATIC_PIPELINE:
        pipeStatic1 = makePipeline({}, {vpLeft}, {scLeft});
        pipeStatic2 = makePipeline({}, {vpLeft, vpRight}, {scLeft, scRight});
        break;
    case Scenario::SCISSOR_STATIC_PIPELINE:
        pipeStatic1 = makePipeline({}, {vpLeft}, {scLeft});
        pipeStatic2 = makePipeline({}, {vpLeft, vpRight}, {scLeft, scBottomRight});
        break;
    case Scenario::VIEWPORT_STATIC_COUNT_DYNAMIC_STATE:
    case Scenario::SCISSOR_STATIC_COUNT_DYNAMIC_STATE:
        pipeDyn1 = makePipeline(classicDynStates, {vpFull}, {scFull});
        pipeDyn2 = makePipeline(classicDynStates, {vpFull, vpFull}, {scFull, scFull});
        break;
    default:
        break;
    }

    tcu::TextureLevel referenceLevel(tcuFormat, fbExtent.x(), fbExtent.y());
    const auto referenceAccess = referenceLevel.getAccess();
    tcu::clear(referenceAccess, kBlack);

    CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const VkCommandBuffer cmdBuffer = *cmd.cmdBuffer;

    const auto drawQuad = [&](int32_t vpIdx, const tcu::Vec4 &color)
    {
        const PushConstants pc{color, vpIdx};
        ctx.vkd.cmdPushConstants(cmdBuffer, *pipelineLayout, pushStages, 0u, static_cast<uint32_t>(sizeof(pc)), &pc);
        ctx.vkd.cmdDraw(cmdBuffer, kVertexCount, 1u, 0u, 0u);
    };

    beginCommandBuffer(ctx.vkd, cmdBuffer);
    renderPass.begin(ctx.vkd, cmdBuffer, renderArea, kBlack);

    switch (params.scenario)
    {
    case Scenario::VIEWPORT_2_1_2:
    {
        pipeWithCount->bind(cmdBuffer);

        // Draw 0: flush wrong slot 1 viewport (vpTopLeft) into hardware state.
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft, vpTopLeft});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scFull, scFull});
        drawQuad(0, kRed);
        drawQuad(1, kRed);

        // Populate CPU slot 1 with vpRight without flushing, then draw with count 1 to clear dirty bits.
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpTopLeft, vpRight});
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scLeft});
        drawQuad(0, kBlue);

        // Increase count 1 -> 2 with {vpLeft, vpRight} matching the CPU array.
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft, vpRight});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scLeft, scRight});
        drawQuad(0, kGreen);
        drawQuad(1, kYellow);

        fillRect(referenceAccess, scLeft, kGreen);
        fillRect(referenceAccess, scRight, kYellow);
        break;
    }

    case Scenario::SCISSOR_2_1_2:
    {
        pipeWithCount->bind(cmdBuffer);

        // Draw 0: flush scTopRight into hardware slot 1 and paint left + top-right red.
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft, vpRight});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scLeft, scTopRight});
        drawQuad(0, kRed);
        drawQuad(1, kRed);

        // Populate CPU slot 1 with scBottomRight without flushing, then draw with count 1.
        setScissorWithCount(ctx.vkd, cmdBuffer, {scTopRight, scBottomRight});
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scLeft});
        drawQuad(0, kBlue);

        // Increase count 1 -> 2 with {scLeft, scBottomRight} matching the CPU array.
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft, vpRight});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scLeft, scBottomRight});
        drawQuad(0, kGreen);
        drawQuad(1, kYellow);

        fillRect(referenceAccess, scLeft, kGreen);
        fillRect(referenceAccess, scTopRight, kRed);
        fillRect(referenceAccess, scBottomRight, kYellow);
        break;
    }

    case Scenario::VIEWPORT_4_1_4:
    {
        pipeWithCount->bind(cmdBuffer);

        // Draw 0: flush small 4x4 viewports into hardware slots 0..3.
        setViewportWithCount(ctx.vkd, cmdBuffer, vpSmallQ);
        setScissorWithCount(ctx.vkd, cmdBuffer, scQ);
        for (int32_t i = 0; i < 4; ++i)
            drawQuad(i, kRed);

        // Populate CPU slots 1..3 with full quadrant viewports without flushing, then draw with count 1.
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpSmallQ[0], vpQ[1], vpQ[2], vpQ[3]});
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpQ[0]});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scQ[0]});
        drawQuad(0, kBlue);

        // Increase count 1 -> 4 with vpQ matching CPU slots 0..3.
        setViewportWithCount(ctx.vkd, cmdBuffer, vpQ);
        setScissorWithCount(ctx.vkd, cmdBuffer, scQ);
        drawQuad(0, kGreen);
        drawQuad(1, kYellow);
        drawQuad(2, kCyan);
        drawQuad(3, kMagenta);

        fillRect(referenceAccess, scQ[0], kGreen);
        fillRect(referenceAccess, scQ[1], kYellow);
        fillRect(referenceAccess, scQ[2], kCyan);
        fillRect(referenceAccess, scQ[3], kMagenta);
        break;
    }

    case Scenario::SCISSOR_4_1_4:
    {
        pipeWithCount->bind(cmdBuffer);

        // Draw 0: flush full quadrant scissors into hardware slots 0..3 and paint background red.
        setViewportWithCount(ctx.vkd, cmdBuffer, vpQ);
        setScissorWithCount(ctx.vkd, cmdBuffer, scQ);
        for (int32_t i = 0; i < 4; ++i)
            drawQuad(i, kRed);

        // Populate CPU slots 1..3 with inner 4x4 scissors without flushing, then draw with count 1.
        setScissorWithCount(ctx.vkd, cmdBuffer, {scQ[0], scInnerQ[1], scInnerQ[2], scInnerQ[3]});
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpQ[0]});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scInnerQ[0]});
        drawQuad(0, kBlue);

        // Increase count 1 -> 4 with scInnerQ matching CPU slots 0..3.
        setViewportWithCount(ctx.vkd, cmdBuffer, vpQ);
        setScissorWithCount(ctx.vkd, cmdBuffer, scInnerQ);
        drawQuad(0, kGreen);
        drawQuad(1, kYellow);
        drawQuad(2, kCyan);
        drawQuad(3, kMagenta);

        fillRect(referenceAccess, scFull, kRed);
        fillRect(referenceAccess, scInnerQ[0], kGreen);
        fillRect(referenceAccess, scInnerQ[1], kYellow);
        fillRect(referenceAccess, scInnerQ[2], kCyan);
        fillRect(referenceAccess, scInnerQ[3], kMagenta);
        break;
    }

    case Scenario::SCISSOR_ZERO_RECT:
    {
        pipeWithCount->bind(cmdBuffer);

        // Fresh command buffer: slot 1 in zero-initialized CPU state already matches scZero {{0,0},{0,0}}.
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scLeft});
        drawQuad(0, kBlue);

        // Increase count 1 -> 2 with slot 1 set to scZero; viewport 1 must be completely clipped.
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft, vpRight});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scLeft, scZero});
        drawQuad(0, kGreen);
        drawQuad(1, kYellow);

        fillRect(referenceAccess, scLeft, kGreen);
        break;
    }

    case Scenario::VIEWPORT_AFTER_SET_VIEWPORT:
    {
        // Draw 0: flush wrong slot 1 viewport (vpLeft) into hardware state.
        pipeWithCount->bind(cmdBuffer);
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft, vpLeft});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scFull, scFull});
        drawQuad(0, kRed);
        drawQuad(1, kRed);

        // Draw 1: pipeline with static viewportCount = 1, populate 2 viewports via vkCmdSetViewport.
        pipeDyn1->bind(cmdBuffer);
        const std::vector<VkViewport> twoVps{vpLeft, vpRight};
        ctx.vkd.cmdSetViewport(cmdBuffer, 0u, 2u, twoVps.data());
        ctx.vkd.cmdSetScissor(cmdBuffer, 0u, 1u, &scLeft);
        drawQuad(0, kBlue);

        // Draw 2: switch back to WITH_COUNT and set 2 viewports identical to CPU slots 0..1.
        pipeWithCount->bind(cmdBuffer);
        setViewportWithCount(ctx.vkd, cmdBuffer, twoVps);
        setScissorWithCount(ctx.vkd, cmdBuffer, {scLeft, scRight});
        drawQuad(0, kGreen);
        drawQuad(1, kYellow);

        fillRect(referenceAccess, scLeft, kGreen);
        fillRect(referenceAccess, scRight, kYellow);
        break;
    }

    case Scenario::SCISSOR_AFTER_SET_SCISSOR:
    {
        // Draw 0: flush scTopRight into hardware slot 1 and paint left + top-right red.
        pipeWithCount->bind(cmdBuffer);
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft, vpRight});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scLeft, scTopRight});
        drawQuad(0, kRed);
        drawQuad(1, kRed);

        // Draw 1: pipeline with static scissorCount = 1, populate 2 scissors via vkCmdSetScissor.
        pipeDyn1->bind(cmdBuffer);
        const std::vector<VkRect2D> twoScs{scLeft, scBottomRight};
        ctx.vkd.cmdSetViewport(cmdBuffer, 0u, 1u, &vpLeft);
        ctx.vkd.cmdSetScissor(cmdBuffer, 0u, 2u, twoScs.data());
        drawQuad(0, kBlue);

        // Draw 2: switch back to WITH_COUNT and set 2 scissors identical to CPU slots 0..1.
        pipeWithCount->bind(cmdBuffer);
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft, vpRight});
        setScissorWithCount(ctx.vkd, cmdBuffer, twoScs);
        drawQuad(0, kGreen);
        drawQuad(1, kYellow);

        fillRect(referenceAccess, scLeft, kGreen);
        fillRect(referenceAccess, scTopRight, kRed);
        fillRect(referenceAccess, scBottomRight, kYellow);
        break;
    }

    case Scenario::VIEWPORT_FROM_DISCARD:
    {
        // Pre-populate CPU slot 0 while viewport_count is 0, then draw with rasterizer discard to clear dirty bits.
        ctx.vkd.cmdSetViewport(cmdBuffer, 0u, 1u, &vpRight);
        ctx.vkd.cmdSetScissor(cmdBuffer, 0u, 1u, &scFull);
        pipeDiscard->bind(cmdBuffer);
        ctx.vkd.cmdDraw(cmdBuffer, kVertexCount, 1u, 0u, 0u);

        // Increase count 0 -> 1 with vpRight matching CPU slot 0.
        pipeWithCount->bind(cmdBuffer);
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpRight});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scFull});
        drawQuad(0, kGreen);

        fillRect(referenceAccess, scRight, kGreen);
        break;
    }

    case Scenario::SCISSOR_FROM_DISCARD:
    {
        // Pre-populate CPU slot 0 while scissor_count is 0, then draw with rasterizer discard to clear dirty bits.
        ctx.vkd.cmdSetViewport(cmdBuffer, 0u, 1u, &vpFull);
        ctx.vkd.cmdSetScissor(cmdBuffer, 0u, 1u, &scRight);
        pipeDiscard->bind(cmdBuffer);
        ctx.vkd.cmdDraw(cmdBuffer, kVertexCount, 1u, 0u, 0u);

        // Increase count 0 -> 1 with scRight matching CPU slot 0.
        pipeWithCount->bind(cmdBuffer);
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpFull});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scRight});
        drawQuad(0, kGreen);

        fillRect(referenceAccess, scRight, kGreen);
        break;
    }

    case Scenario::VIEWPORT_STATIC_PIPELINE:
    {
        // Draw 0: flush wrong slot 1 viewport (vpLeft) into hardware state.
        pipeWithCount->bind(cmdBuffer);
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft, vpLeft});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scFull, scFull});
        drawQuad(0, kRed);
        drawQuad(1, kRed);

        // Populate CPU slot 1 with vpRight without flushing, then bind static 1-viewport pipeline and draw.
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft, vpRight});
        pipeStatic1->bind(cmdBuffer);
        drawQuad(0, kBlue);

        // Bind static 2-viewport pipeline ({vpLeft, vpRight}) increasing static count 1 -> 2.
        pipeStatic2->bind(cmdBuffer);
        drawQuad(0, kGreen);
        drawQuad(1, kYellow);

        fillRect(referenceAccess, scLeft, kGreen);
        fillRect(referenceAccess, scRight, kYellow);
        break;
    }

    case Scenario::SCISSOR_STATIC_PIPELINE:
    {
        // Draw 0: flush scTopRight into hardware slot 1 and paint left + top-right red.
        pipeWithCount->bind(cmdBuffer);
        setViewportWithCount(ctx.vkd, cmdBuffer, {vpLeft, vpRight});
        setScissorWithCount(ctx.vkd, cmdBuffer, {scLeft, scTopRight});
        drawQuad(0, kRed);
        drawQuad(1, kRed);

        // Populate CPU slot 1 with scBottomRight without flushing, then bind static 1-scissor pipeline and draw.
        setScissorWithCount(ctx.vkd, cmdBuffer, {scLeft, scBottomRight});
        pipeStatic1->bind(cmdBuffer);
        drawQuad(0, kBlue);

        // Bind static 2-scissor pipeline ({scLeft, scBottomRight}) increasing static count 1 -> 2.
        pipeStatic2->bind(cmdBuffer);
        drawQuad(0, kGreen);
        drawQuad(1, kYellow);

        fillRect(referenceAccess, scLeft, kGreen);
        fillRect(referenceAccess, scTopRight, kRed);
        fillRect(referenceAccess, scBottomRight, kYellow);
        break;
    }

    case Scenario::VIEWPORT_STATIC_COUNT_DYNAMIC_STATE:
    {
        // Draw 0: flush wrong slot 1 viewport (vpLeft) with static viewportCount = 2.
        pipeDyn2->bind(cmdBuffer);
        const std::vector<VkViewport> wrongVps{vpLeft, vpLeft};
        const std::vector<VkRect2D> fullScs{scFull, scFull};
        ctx.vkd.cmdSetViewport(cmdBuffer, 0u, 2u, wrongVps.data());
        ctx.vkd.cmdSetScissor(cmdBuffer, 0u, 2u, fullScs.data());
        drawQuad(0, kRed);
        drawQuad(1, kRed);

        // Draw 1: bind static viewportCount = 1 pipeline and set 2 dynamic viewports {vpLeft, vpRight}.
        pipeDyn1->bind(cmdBuffer);
        const std::vector<VkViewport> finalVps{vpLeft, vpRight};
        const std::vector<VkRect2D> finalScs{scLeft, scRight};
        ctx.vkd.cmdSetViewport(cmdBuffer, 0u, 2u, finalVps.data());
        ctx.vkd.cmdSetScissor(cmdBuffer, 0u, 2u, finalScs.data());
        drawQuad(0, kBlue);

        // Draw 2: bind static viewportCount = 2 pipeline without re-calling vkCmdSetViewport.
        pipeDyn2->bind(cmdBuffer);
        drawQuad(0, kGreen);
        drawQuad(1, kYellow);

        fillRect(referenceAccess, scLeft, kGreen);
        fillRect(referenceAccess, scRight, kYellow);
        break;
    }

    case Scenario::SCISSOR_STATIC_COUNT_DYNAMIC_STATE:
    {
        // Draw 0: flush scTopRight into hardware slot 1 with static scissorCount = 2.
        pipeDyn2->bind(cmdBuffer);
        const std::vector<VkViewport> twoVps{vpLeft, vpRight};
        const std::vector<VkRect2D> initScs{scLeft, scTopRight};
        ctx.vkd.cmdSetViewport(cmdBuffer, 0u, 2u, twoVps.data());
        ctx.vkd.cmdSetScissor(cmdBuffer, 0u, 2u, initScs.data());
        drawQuad(0, kRed);
        drawQuad(1, kRed);

        // Draw 1: bind static scissorCount = 1 pipeline and set 2 dynamic scissors {scLeft, scBottomRight}.
        pipeDyn1->bind(cmdBuffer);
        const std::vector<VkRect2D> finalScs{scLeft, scBottomRight};
        ctx.vkd.cmdSetScissor(cmdBuffer, 0u, 2u, finalScs.data());
        drawQuad(0, kBlue);

        // Draw 2: bind static scissorCount = 2 pipeline without re-calling vkCmdSetScissor.
        pipeDyn2->bind(cmdBuffer);
        drawQuad(0, kGreen);
        drawQuad(1, kYellow);

        fillRect(referenceAccess, scLeft, kGreen);
        fillRect(referenceAccess, scTopRight, kRed);
        fillRect(referenceAccess, scBottomRight, kYellow);
        break;
    }

    default:
        DE_ASSERT(false);
        break;
    }

    renderPass.end(ctx.vkd, cmdBuffer);
    copyImageToBuffer(ctx.vkd, cmdBuffer, colorBuffer.getImage(), colorBuffer.getBuffer(), fbExtent.swizzle(0, 1),
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 1u,
                      VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    invalidateAlloc(ctx.vkd, ctx.device, colorBuffer.getBufferAllocation());
    const tcu::ConstPixelBufferAccess resultAccess(tcuFormat, fbExtent, colorBuffer.getBufferAllocation().getHostPtr());

    auto &log = context.getTestContext().getLog();
    if (!tcu::floatThresholdCompare(log, "Result", "", referenceAccess, resultAccess, threshold,
                                    tcu::COMPARE_LOG_ON_ERROR))
        return tcu::TestStatus::fail("Unexpected color in result buffer; check log for details");

    return tcu::TestStatus::pass("Pass");
}

} // namespace VPCountIncrease

#ifndef CTS_USES_VULKANSC
// Core Vulkan 1.3 dynamic depth/stencil test enable on a minimal device.
//
// TEST MECHANISM:
//
// Since Vulkan 1.3, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE and VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE are core and can be
// used without enabling any feature. The default device enables every supported feature, including the extended
// dynamic state ones, so implementations could wrongly gate the code paths for these states on those features and
// the default device would never notice. These cases use a custom device created with the default instance API version
// and no features enabled at all. The only extension it may have is VK_EXT_shader_stencil_export.
//
// The fragment shader writes a depth or stencil value that differs from the one the fixed-function pipeline would use,
// so the implementation may need to handle the shader output differently depending on the dynamic test enable value.
//
//   clear depth to 0.5 or stencil to 0
//   bind pipeline with dynamic depth or stencil test enable
//   left half (dynamic scissor):  set test enable to false, draw (no depth or stencil writes)
//   right half (dynamic scissor): set test enable to true, draw
//
// Depth case: vertex depth 0.75, gl_FragDepth 0.25, depth compare op LESS, depth writes enabled. The right half only
// passes the depth test and stores 0.25 if the shader value is used.
//
// Stencil case: static stencil reference 1, gl_FragStencilRefARB 2, compare op ALWAYS, pass op REPLACE. The right half
// stores 2 if the shader value is used.
//
// In both cases, the color buffer must be fully covered by the geometry color, and the depth/stencil buffer must keep
// the clear value on the left half and contain the shader value on the right half.
namespace CoreMinimalDevice
{

struct Params
{
    VkImageAspectFlagBits aspect; // Depth or stencil: aspect being tested and copied for verification.

    bool isDepth() const
    {
        DE_ASSERT(aspect == VK_IMAGE_ASPECT_DEPTH_BIT || aspect == VK_IMAGE_ASPECT_STENCIL_BIT);
        return (aspect == VK_IMAGE_ASPECT_DEPTH_BIT);
    }
};

using ParamsPtr = std::shared_ptr<const Params>;

constexpr float kClearDepth      = 0.5f;
constexpr float kVertexDepth     = 0.75f;
constexpr float kFragDepth       = 0.25f;
constexpr uint32_t kClearStencil = 0u;
constexpr uint32_t kStencilRef   = 1u;
constexpr uint32_t kFragStencil  = 2u;

const tcu::Vec4 kClearColor(0.0f, 0.0f, 0.0f, 1.0f);
const tcu::Vec4 kGeomColor(0.0f, 0.0f, 1.0f, 1.0f); // Must match the fragment shader.

// Returns VK_FORMAT_UNDEFINED if no suitable format is found.
VkFormat chooseDepthStencilFormat(const InstanceInterface &vki, VkPhysicalDevice physicalDevice, bool isDepth)
{
    // D16 must support depth/stencil attachments and sampling, and sampling implies transfer source in Vulkan 1.1+.
    if (isDepth)
        return VK_FORMAT_D16_UNORM;

    const VkFormatFeatureFlags requiredFeatures =
        (VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT);

    // One of these must support depth/stencil attachments, but transfer source support is not guaranteed.
    const std::vector<VkFormat> candidates{VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT};

    for (const auto format : candidates)
    {
        const auto properties = getPhysicalDeviceFormatProperties(vki, physicalDevice, format);
        if ((properties.optimalTilingFeatures & requiredFeatures) == requiredFeatures)
            return format;
    }

    return VK_FORMAT_UNDEFINED;
}

class CoreMinimalDeviceInstance : public vkt::TestInstance
{
public:
    CoreMinimalDeviceInstance(Context &context, ParamsPtr params) : vkt::TestInstance(context), m_params(params)
    {
    }

    tcu::TestStatus iterate() override;

protected:
    const ParamsPtr m_params;
};

class CoreMinimalDeviceCase : public vkt::TestCase
{
public:
    CoreMinimalDeviceCase(tcu::TestContext &testCtx, const std::string &name, ParamsPtr params)
        : vkt::TestCase(testCtx, name)
        , m_params(params)
    {
    }

    void checkSupport(Context &context) const override;
    void initPrograms(vk::SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override;
    std::string getRequiredCapabilitiesId() const override;
    void initDeviceCapabilities(DevCaps &caps) override;

protected:
    const ParamsPtr m_params;
};

void CoreMinimalDeviceCase::checkSupport(Context &context) const
{
    if (!context.contextSupports(vk::ApiVersion(0u, 1u, 3u, 0u)))
        TCU_THROW(NotSupportedError, "Vulkan 1.3 not supported");

    if (!m_params->isDepth())
        context.requireDeviceFunctionality("VK_EXT_shader_stencil_export");

    const auto format =
        chooseDepthStencilFormat(context.getInstanceInterface(), context.getPhysicalDevice(), m_params->isDepth());
    if (format == VK_FORMAT_UNDEFINED)
        TCU_THROW(NotSupportedError, "No suitable depth/stencil format found");
}

void CoreMinimalDeviceCase::initPrograms(vk::SourceCollections &programCollection) const
{
    // Full-screen triangle strip.
    std::ostringstream vert;
    vert << "#version 460\n"
         << "void main (void) {\n"
         << "    const float x = (((gl_VertexIndex & 2) == 0) ? -1.0 : 1.0);\n"
         << "    const float y = (((gl_VertexIndex & 1) == 0) ? -1.0 : 1.0);\n"
         << "    gl_Position = vec4(x, y, " << kVertexDepth << ", 1.0);\n"
         << "}\n";
    programCollection.glslSources.add("vert") << glu::VertexSource(vert.str());

    const bool isDepth = m_params->isDepth();

    std::ostringstream frag;
    frag << "#version 460\n"
         << (isDepth ? "" : "#extension GL_ARB_shader_stencil_export : require\n")
         << "layout (location=0) out vec4 outColor;\n"
         << "void main (void) {\n"
         << (isDepth ? "    gl_FragDepth = " : "    gl_FragStencilRefARB = ")
         << (isDepth ? std::to_string(kFragDepth) : std::to_string(kFragStencil)) << ";\n"
         << "    outColor = vec4" << kGeomColor << ";\n"
         << "}\n";
    programCollection.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

TestInstance *CoreMinimalDeviceCase::createInstance(Context &context) const
{
    return new CoreMinimalDeviceInstance(context, m_params);
}

std::string CoreMinimalDeviceCase::getRequiredCapabilitiesId() const
{
    // Both cases can share the same device.
    return typeid(CoreMinimalDeviceCase).name();
}

void CoreMinimalDeviceCase::initDeviceCapabilities(DevCaps &caps)
{
    // Deliberately do not enable any feature: the dynamic states used by these cases must work without them. The
    // extension is only added if supported, and it is harmless for the depth case.
    caps.addExtension("VK_EXT_shader_stencil_export");
}

tcu::TestStatus CoreMinimalDeviceInstance::iterate()
{
    const auto ctx      = m_context.getContextCommonData();
    const bool isDepth  = m_params->isDepth();
    const auto dsFormat = chooseDepthStencilFormat(ctx.vki, ctx.physicalDevice, isDepth);
    const tcu::IVec3 fbExtent(2, 1, 1); // One pixel for each half.
    const auto vkExtent    = makeExtent3D(fbExtent);
    const auto colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    const auto colorUsage  = (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    const auto dsUsage     = (VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    const auto tcuDSFormat = mapVkFormat(dsFormat);
    const auto dsAspects   = getImageAspectFlags(tcuDSFormat);
    const auto bindPoint   = VK_PIPELINE_BIND_POINT_GRAPHICS;
    const auto dsSRR       = makeImageSubresourceRange(dsAspects, 0u, 1u, 0u, 1u);
    const auto copyFormat  = getEffectiveDepthStencilTextureFormat(
        tcuDSFormat, (isDepth ? tcu::Sampler::MODE_DEPTH : tcu::Sampler::MODE_STENCIL));
    const auto halfWidth  = fbExtent.x() / 2;
    const auto halfWidthU = static_cast<uint32_t>(halfWidth);
    const auto kDrawCount = 2u;
    const auto dsStages   = (VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT);
    const auto dynamicTestEnable =
        (isDepth ? VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE : VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE);

    ImageWithBuffer colorBuffer(ctx.vkd, ctx.device, ctx.allocator, vkExtent, colorFormat, colorUsage,
                                VK_IMAGE_TYPE_2D);
    ImageWithBuffer dsBuffer(ctx.vkd, ctx.device, ctx.allocator, vkExtent, dsFormat, dsUsage, VK_IMAGE_TYPE_2D, dsSRR);

    const auto renderPass = makeRenderPass(ctx.vkd, ctx.device, colorFormat, dsFormat);
    const std::vector<VkImageView> imageViews{colorBuffer.getImageView(), dsBuffer.getImageView()};
    const auto framebuffer = makeFramebuffer(ctx.vkd, ctx.device, *renderPass, de::sizeU32(imageViews),
                                             de::dataOrNull(imageViews), vkExtent.width, vkExtent.height);

    const auto &binaries  = m_context.getBinaryCollection();
    const auto vertModule = createShaderModule(ctx.vkd, ctx.device, binaries.get("vert"));
    const auto fragModule = createShaderModule(ctx.vkd, ctx.device, binaries.get("frag"));

    const auto pipelineLayout = makePipelineLayout(ctx.vkd, ctx.device);

    const VkPipelineVertexInputStateCreateInfo vertexInputStateCreateInfo = initVulkanStructureConst();

    const auto stencilOpState = makeStencilOpState(VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_KEEP,
                                                   VK_COMPARE_OP_ALWAYS, 0xFFu, 0xFFu, kStencilRef);

    // The static test enable values are ignored because they are dynamic.
    VkPipelineDepthStencilStateCreateInfo depthStencilStateCreateInfo = initVulkanStructure();
    depthStencilStateCreateInfo.depthTestEnable                       = makeVkBool(isDepth);
    depthStencilStateCreateInfo.depthWriteEnable                      = makeVkBool(isDepth);
    depthStencilStateCreateInfo.depthCompareOp                        = VK_COMPARE_OP_LESS;
    depthStencilStateCreateInfo.stencilTestEnable                     = makeVkBool(!isDepth);
    depthStencilStateCreateInfo.front                                 = stencilOpState;
    depthStencilStateCreateInfo.back                                  = stencilOpState;

    const std::vector<VkDynamicState> dynamicStates{VK_DYNAMIC_STATE_SCISSOR, dynamicTestEnable};

    const VkPipelineDynamicStateCreateInfo dynamicStateCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                              // const void* pNext;
        0u,                                                   // VkPipelineDynamicStateCreateFlags flags;
        de::sizeU32(dynamicStates),                           // uint32_t dynamicStateCount;
        de::dataOrNull(dynamicStates),                        // const VkDynamicState* pDynamicStates;
    };

    const std::vector<VkViewport> viewports(1u, makeViewport(vkExtent));
    const std::vector<VkRect2D> scissors(1u, makeRect2D(vkExtent));

    const auto pipeline = makeGraphicsPipeline(
        ctx.vkd, ctx.device, *pipelineLayout, *vertModule, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, *fragModule,
        *renderPass, viewports, scissors, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 0u, 0u, &vertexInputStateCreateInfo,
        nullptr, nullptr, &depthStencilStateCreateInfo, nullptr, &dynamicStateCreateInfo);

    CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = cmd.cmdBuffer.get();

    beginCommandBuffer(ctx.vkd, cmdBuffer);
    beginRenderPass(ctx.vkd, cmdBuffer, *renderPass, *framebuffer, scissors.at(0u), kClearColor, kClearDepth,
                    kClearStencil);
    ctx.vkd.cmdBindPipeline(cmdBuffer, bindPoint, *pipeline);
    for (uint32_t drawIdx = 0u; drawIdx < kDrawCount; ++drawIdx)
    {
        // First draw: left half with the test disabled. Second draw: right half with the test enabled.
        const auto testEnable = makeVkBool(drawIdx > 0u);
        const auto scissor    = makeRect2D(halfWidth * static_cast<int32_t>(drawIdx), 0, halfWidthU, vkExtent.height);

        ctx.vkd.cmdSetScissor(cmdBuffer, 0u, 1u, &scissor);
        if (isDepth)
            ctx.vkd.cmdSetDepthTestEnable(cmdBuffer, testEnable);
        else
            ctx.vkd.cmdSetStencilTestEnable(cmdBuffer, testEnable);
        ctx.vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
    }
    endRenderPass(ctx.vkd, cmdBuffer);
    copyImageToBuffer(ctx.vkd, cmdBuffer, colorBuffer.getImage(), colorBuffer.getBuffer(), fbExtent.swizzle(0, 1),
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 1u,
                      VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    copyImageToBuffer(ctx.vkd, cmdBuffer, dsBuffer.getImage(), dsBuffer.getBuffer(), fbExtent.swizzle(0, 1),
                      VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                      1u, dsAspects, m_params->aspect, dsStages);
    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    invalidateAlloc(ctx.vkd, ctx.device, colorBuffer.getBufferAllocation());
    invalidateAlloc(ctx.vkd, ctx.device, dsBuffer.getBufferAllocation());

    auto &log = m_context.getTestContext().getLog();
    std::vector<std::string> failures;

    // Color buffer: fully covered by the geometry.
    {
        const tcu::Vec4 threshold(0.0f, 0.0f, 0.0f, 0.0f);
        const tcu::ConstPixelBufferAccess resultAccess(mapVkFormat(colorFormat), fbExtent,
                                                       colorBuffer.getBufferAllocation().getHostPtr());

        if (!tcu::floatThresholdCompare(log, "ColorResult", "", kGeomColor, resultAccess, threshold,
                                        tcu::COMPARE_LOG_ON_ERROR))
            failures.push_back("color buffer");
    }

    // Depth/stencil buffer: clear value on the left half, shader value on the right half.
    {
        const tcu::ConstPixelBufferAccess resultAccess(copyFormat, fbExtent,
                                                       dsBuffer.getBufferAllocation().getHostPtr());

        tcu::TextureLevel referenceLevel(copyFormat, fbExtent.x(), fbExtent.y());
        const auto referenceAccess = referenceLevel.getAccess();
        const auto leftHalf        = tcu::getSubregion(referenceAccess, 0, 0, halfWidth, fbExtent.y());
        const auto rightHalf       = tcu::getSubregion(referenceAccess, halfWidth, 0, halfWidth, fbExtent.y());

        if (isDepth)
        {
            tcu::clearDepth(leftHalf, kClearDepth);
            tcu::clearDepth(rightHalf, kFragDepth);
        }
        else
        {
            tcu::clearStencil(leftHalf, static_cast<int>(kClearStencil));
            tcu::clearStencil(rightHalf, static_cast<int>(kFragStencil));
        }

        // Allow a 1-unit error for D16 (the only depth format used). Stencil values are compared exactly.
        const float depthThreshold = 1.0f / 65535.0f;

        if (!tcu::dsThresholdCompare(log, "DepthStencilResult", "", referenceAccess, resultAccess, depthThreshold,
                                     tcu::COMPARE_LOG_ON_ERROR))
            failures.push_back(isDepth ? "depth buffer" : "stencil buffer");
    }

    if (!failures.empty())
    {
        std::ostringstream msg;
        msg << "Unexpected contents in";
        for (size_t i = 0; i < failures.size(); ++i)
            msg << ((i == 0) ? " " : " and ") << failures.at(i);
        msg << "; check log for details --";
        TCU_FAIL(msg.str());
    }

    return tcu::TestStatus::pass("Pass");
}

} // namespace CoreMinimalDevice
#endif // CTS_USES_VULKANSC

using GroupPtr = de::MovePtr<tcu::TestCaseGroup>;

} // anonymous namespace

tcu::TestCaseGroup *createExtendedDynamicStateMiscTests(tcu::TestContext &testCtx,
                                                        vk::PipelineConstructionType pipelineConstructionType)
{
    GroupPtr miscGroup(new tcu::TestCaseGroup(testCtx, "misc"));

    addFunctionCaseWithPrograms(miscGroup.get(), "sample_shading_dynamic_sample_count",
                                sampleShadingWithDynamicSampleCountSupport, sampleShadingWithDynamicSampleCountPrograms,
                                sampleShadingWithDynamicSampleCount, pipelineConstructionType);

#ifndef CTS_USES_VULKANSC
    if (!isConstructionTypeShaderObject(pipelineConstructionType))
    {
        const std::vector<VkSampleCountFlagBits> sampleCounts{
            VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_2_BIT,  VK_SAMPLE_COUNT_4_BIT,
            VK_SAMPLE_COUNT_8_BIT, VK_SAMPLE_COUNT_16_BIT,
        };

        for (size_t i = 0; i < sampleCounts.size(); ++i)
            for (size_t j = i + 1; j < sampleCounts.size(); ++j)
            {
                const auto staticCount = sampleCounts.at(i);
                const auto dynamicCount =
                    sampleCounts.at(j); // The actual dynamic count is always greater than the static value.

                const DSS::Params params{
                    pipelineConstructionType,
                    staticCount,
                    dynamicCount,
                };
                const auto testName = "dynamic_sample_shading_static_" + std::to_string(staticCount) + "_dynamic_" +
                                      std::to_string(dynamicCount);
                addFunctionCaseWithPrograms(miscGroup.get(), testName, dynamicSampleShadingSupport,
                                            dynamicSampleShadingPrograms, dynamicSampleShadingTest, params);
            }
    }

    // These cases need a custom device without extension features, so other construction types cannot be used.
    if (pipelineConstructionType == PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC)
    {
        using namespace CoreMinimalDevice;

        miscGroup->addChild(
            new CoreMinimalDeviceCase(testCtx, "core_depth_test_enable_frag_depth_minimal_device",
                                      std::make_shared<const Params>(Params{VK_IMAGE_ASPECT_DEPTH_BIT})));
        miscGroup->addChild(
            new CoreMinimalDeviceCase(testCtx, "core_stencil_test_enable_stencil_export_minimal_device",
                                      std::make_shared<const Params>(Params{VK_IMAGE_ASPECT_STENCIL_BIT})));
    }
#endif // CTS_USES_VULKANSC

    {
        using VPCountIncrease::Scenario;

        const std::pair<const char *, Scenario> allConstructionCases[] = {
            {"viewport_count_increase_2_1_2", Scenario::VIEWPORT_2_1_2},
            {"scissor_count_increase_2_1_2", Scenario::SCISSOR_2_1_2},
            {"viewport_count_increase_4_1_4", Scenario::VIEWPORT_4_1_4},
            {"scissor_count_increase_4_1_4", Scenario::SCISSOR_4_1_4},
            {"scissor_count_increase_zero_rect", Scenario::SCISSOR_ZERO_RECT},
        };

        for (const auto &entry : allConstructionCases)
        {
            const VPCountIncrease::Params params{pipelineConstructionType, entry.second};
            addFunctionCaseWithPrograms(miscGroup.get(), entry.first,
                                        VPCountIncrease::checkViewportScissorCountIncreaseSupport,
                                        VPCountIncrease::initViewportScissorCountIncreasePrograms,
                                        VPCountIncrease::viewportScissorCountIncreaseTest, params);
        }

        if (!isConstructionTypeShaderObject(pipelineConstructionType))
        {
            const std::pair<const char *, Scenario> pipelineOnlyCases[] = {
                {"viewport_count_increase_after_set_viewport", Scenario::VIEWPORT_AFTER_SET_VIEWPORT},
                {"scissor_count_increase_after_set_scissor", Scenario::SCISSOR_AFTER_SET_SCISSOR},
                {"viewport_count_increase_from_discard", Scenario::VIEWPORT_FROM_DISCARD},
                {"scissor_count_increase_from_discard", Scenario::SCISSOR_FROM_DISCARD},
                {"viewport_count_increase_static_pipeline", Scenario::VIEWPORT_STATIC_PIPELINE},
                {"scissor_count_increase_static_pipeline", Scenario::SCISSOR_STATIC_PIPELINE},
                {"viewport_count_increase_static_count_dynamic_state", Scenario::VIEWPORT_STATIC_COUNT_DYNAMIC_STATE},
                {"scissor_count_increase_static_count_dynamic_state", Scenario::SCISSOR_STATIC_COUNT_DYNAMIC_STATE},
            };

            for (const auto &entry : pipelineOnlyCases)
            {
                const VPCountIncrease::Params params{pipelineConstructionType, entry.second};
                addFunctionCaseWithPrograms(miscGroup.get(), entry.first,
                                            VPCountIncrease::checkViewportScissorCountIncreaseSupport,
                                            VPCountIncrease::initViewportScissorCountIncreasePrograms,
                                            VPCountIncrease::viewportScissorCountIncreaseTest, params);
            }
        }
    }

    return miscGroup.release();
}

} // namespace pipeline
} // namespace vkt
