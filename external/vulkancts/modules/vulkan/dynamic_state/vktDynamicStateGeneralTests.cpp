/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2015 The Khronos Group Inc.
 * Copyright (c) 2015 Intel Corporation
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
 * \brief Dynamic State Tests - General
 *//*--------------------------------------------------------------------*/

#include "vktDynamicStateGeneralTests.hpp"

#include "vktTestCaseUtil.hpp"
#include "vktDynamicStateTestCaseUtil.hpp"
#include "vktDynamicStateBaseClass.hpp"
#include "vktDrawCreateInfoUtil.hpp"
#include "vktDrawImageObjectUtil.hpp"
#include "vktDrawBufferObjectUtil.hpp"

#include "vkImageUtil.hpp"
#include "vkCmdUtil.hpp"

#include "tcuTestLog.hpp"
#include "tcuResource.hpp"
#include "tcuImageCompare.hpp"
#include "tcuTextureUtil.hpp"
#include "tcuRGBA.hpp"

#include "vkDefs.hpp"
#include "vkCmdUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkBarrierUtil.hpp"
#include <cstring>

namespace vkt
{
namespace DynamicState
{

using namespace Draw;

namespace
{

class StateSwitchTestInstance : public DynamicStateBaseClass
{
public:
    StateSwitchTestInstance(Context &context, vk::PipelineConstructionType pipelineConstructionType,
                            const ShaderMap &shaders)
        : DynamicStateBaseClass(context, pipelineConstructionType, shaders.at(glu::SHADERTYPE_VERTEX),
                                shaders.at(glu::SHADERTYPE_FRAGMENT), shaders.at(glu::SHADERTYPE_MESH))
    {
        m_data.push_back(PositionColorVertex(tcu::Vec4(-1.0f, 1.0f, 1.0f, 1.0f), tcu::RGBA::green().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(1.0f, 1.0f, 1.0f, 1.0f), tcu::RGBA::green().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(-1.0f, -1.0f, 1.0f, 1.0f), tcu::RGBA::green().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(1.0f, -1.0f, 1.0f, 1.0f), tcu::RGBA::green().toVec()));

        DynamicStateBaseClass::initialize();
    }

    virtual tcu::TestStatus iterate(void)
    {
        tcu::TestLog &log         = m_context.getTestContext().getLog();
        const vk::VkQueue queue   = m_context.getUniversalQueue();
        const vk::VkDevice device = m_context.getDevice();

        beginRenderPass();

        // bind states here
        vk::VkViewport viewport = {0, 0, (float)WIDTH, (float)HEIGHT, 0.0f, 0.0f};
        vk::VkRect2D scissor_1  = {{0, 0}, {WIDTH / 2, HEIGHT / 2}};
        vk::VkRect2D scissor_2  = {{WIDTH / 2, HEIGHT / 2}, {WIDTH / 2, HEIGHT / 2}};

        setDynamicRasterizationState();
        setDynamicBlendState();
        setDynamicDepthStencilState();

        m_pipeline.bind(*m_cmdBuffer);

#ifndef CTS_USES_VULKANSC
        if (m_isMesh)
        {
            const auto numVert = static_cast<uint32_t>(m_data.size());
            DE_ASSERT(numVert >= 2u);

            m_vk.cmdBindDescriptorSets(*m_cmdBuffer, vk::VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout.get(), 0u,
                                       1u, &m_descriptorSet.get(), 0u, nullptr);
            pushVertexOffset(0u, *m_pipelineLayout);

            // bind first state
            setDynamicViewportState(1, &viewport, &scissor_1);
            m_vk.cmdDrawMeshTasksEXT(*m_cmdBuffer, numVert - 2u, 1u, 1u);

            // bind second state
            setDynamicViewportState(1, &viewport, &scissor_2);
            m_vk.cmdDrawMeshTasksEXT(*m_cmdBuffer, numVert - 2u, 1u, 1u);
        }
        else
#endif // CTS_USES_VULKANSC
        {
            const vk::VkDeviceSize vertexBufferOffset = 0;
            const vk::VkBuffer vertexBuffer           = m_vertexBuffer->object();
            m_vk.cmdBindVertexBuffers(*m_cmdBuffer, 0, 1, &vertexBuffer, &vertexBufferOffset);

            // bind first state
            setDynamicViewportState(1, &viewport, &scissor_1);
            m_vk.cmdDraw(*m_cmdBuffer, static_cast<uint32_t>(m_data.size()), 1, 0, 0);

            // bind second state
            setDynamicViewportState(1, &viewport, &scissor_2);
            m_vk.cmdDraw(*m_cmdBuffer, static_cast<uint32_t>(m_data.size()), 1, 0, 0);
        }

        m_renderPass.end(m_vk, *m_cmdBuffer);
        endCommandBuffer(m_vk, *m_cmdBuffer);

        submitCommandsAndWait(m_vk, device, queue, m_cmdBuffer.get());

        //validation
        tcu::Texture2D referenceFrame(vk::mapVkFormat(m_colorAttachmentFormat), (int)(0.5f + static_cast<float>(WIDTH)),
                                      (int)(0.5f + static_cast<float>(HEIGHT)));
        referenceFrame.allocLevel(0);

        const int32_t frameWidth  = referenceFrame.getWidth();
        const int32_t frameHeight = referenceFrame.getHeight();

        tcu::clear(referenceFrame.getLevel(0), tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f));

        for (int y = 0; y < frameHeight; y++)
        {
            const float yCoord = (float)(y / (0.5 * frameHeight)) - 1.0f;

            for (int x = 0; x < frameWidth; x++)
            {
                const float xCoord = (float)(x / (0.5 * frameWidth)) - 1.0f;

                if ((yCoord >= -1.0f && yCoord <= 0.0f && xCoord >= -1.0f && xCoord <= 0.0f) ||
                    (yCoord > 0.0f && yCoord <= 1.0f && xCoord > 0.0f && xCoord < 1.0f))
                    referenceFrame.getLevel(0).setPixel(tcu::Vec4(0.0f, 1.0f, 0.0f, 1.0f), x, y);
            }
        }

        const vk::VkOffset3D zeroOffset = {0, 0, 0};
        const tcu::ConstPixelBufferAccess renderedFrame =
            m_colorTargetImage->readSurface(queue, m_context.getDefaultAllocator(), vk::VK_IMAGE_LAYOUT_GENERAL,
                                            zeroOffset, WIDTH, HEIGHT, vk::VK_IMAGE_ASPECT_COLOR_BIT);

        if (!tcu::fuzzyCompare(log, "Result", "Image comparison result", referenceFrame.getLevel(0), renderedFrame,
                               0.05f, tcu::COMPARE_LOG_RESULT))
        {

            return tcu::TestStatus(QP_TEST_RESULT_FAIL, "Image verification failed");
        }

        return tcu::TestStatus(QP_TEST_RESULT_PASS, "Image verification passed");
    }
};

class BindOrderTestInstance : public DynamicStateBaseClass
{
public:
    BindOrderTestInstance(Context &context, vk::PipelineConstructionType pipelineConstructionType,
                          const ShaderMap &shaders)
        : DynamicStateBaseClass(context, pipelineConstructionType, shaders.at(glu::SHADERTYPE_VERTEX),
                                shaders.at(glu::SHADERTYPE_FRAGMENT), shaders.at(glu::SHADERTYPE_MESH))
    {
        m_data.push_back(PositionColorVertex(tcu::Vec4(-1.0f, 1.0f, 1.0f, 1.0f), tcu::RGBA::green().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(1.0f, 1.0f, 1.0f, 1.0f), tcu::RGBA::green().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(-1.0f, -1.0f, 1.0f, 1.0f), tcu::RGBA::green().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(1.0f, -1.0f, 1.0f, 1.0f), tcu::RGBA::green().toVec()));

        DynamicStateBaseClass::initialize();
    }

    virtual tcu::TestStatus iterate(void)
    {
        tcu::TestLog &log         = m_context.getTestContext().getLog();
        const vk::VkQueue queue   = m_context.getUniversalQueue();
        const vk::VkDevice device = m_context.getDevice();

        beginRenderPass();

        // bind states here
        vk::VkViewport viewport = {0.0f, 0.0f, (float)WIDTH, (float)HEIGHT, 0.0f, 0.0f};
        vk::VkRect2D scissor_1  = {{0, 0}, {WIDTH / 2, HEIGHT / 2}};
        vk::VkRect2D scissor_2  = {{WIDTH / 2, HEIGHT / 2}, {WIDTH / 2, HEIGHT / 2}};

        setDynamicRasterizationState();
        setDynamicBlendState();
        setDynamicDepthStencilState();
        setDynamicViewportState(1, &viewport, &scissor_1);

        m_pipeline.bind(*m_cmdBuffer);

#ifndef CTS_USES_VULKANSC
        if (m_isMesh)
        {
            const auto numVert = static_cast<uint32_t>(m_data.size());
            DE_ASSERT(numVert >= 2u);

            m_vk.cmdBindDescriptorSets(*m_cmdBuffer, vk::VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout.get(), 0u,
                                       1u, &m_descriptorSet.get(), 0u, nullptr);
            pushVertexOffset(0u, *m_pipelineLayout);

            // rebind in different order
            setDynamicBlendState();
            setDynamicRasterizationState();
            setDynamicDepthStencilState();

            // bind first state
            setDynamicViewportState(1, &viewport, &scissor_1);
            m_vk.cmdDrawMeshTasksEXT(*m_cmdBuffer, numVert - 2u, 1u, 1u);

            setDynamicViewportState(1, &viewport, &scissor_2);
            m_vk.cmdDrawMeshTasksEXT(*m_cmdBuffer, numVert - 2u, 1u, 1u);
        }
        else
#endif // CTS_USES_VULKANSC
        {
            const vk::VkDeviceSize vertexBufferOffset = 0;
            const vk::VkBuffer vertexBuffer           = m_vertexBuffer->object();
            m_vk.cmdBindVertexBuffers(*m_cmdBuffer, 0, 1, &vertexBuffer, &vertexBufferOffset);

            // rebind in different order
            setDynamicBlendState();
            setDynamicRasterizationState();
            setDynamicDepthStencilState();

            // bind first state
            setDynamicViewportState(1, &viewport, &scissor_1);
            m_vk.cmdDraw(*m_cmdBuffer, static_cast<uint32_t>(m_data.size()), 1, 0, 0);

            setDynamicViewportState(1, &viewport, &scissor_2);
            m_vk.cmdDraw(*m_cmdBuffer, static_cast<uint32_t>(m_data.size()), 1, 0, 0);
        }

        m_renderPass.end(m_vk, *m_cmdBuffer);
        endCommandBuffer(m_vk, *m_cmdBuffer);

        submitCommandsAndWait(m_vk, device, queue, m_cmdBuffer.get());

        //validation
        tcu::Texture2D referenceFrame(vk::mapVkFormat(m_colorAttachmentFormat), (int)(0.5f + static_cast<float>(WIDTH)),
                                      (int)(0.5f + static_cast<float>(HEIGHT)));
        referenceFrame.allocLevel(0);

        const int32_t frameWidth  = referenceFrame.getWidth();
        const int32_t frameHeight = referenceFrame.getHeight();

        tcu::clear(referenceFrame.getLevel(0), tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f));

        for (int y = 0; y < frameHeight; y++)
        {
            const float yCoord = (float)(y / (0.5 * frameHeight)) - 1.0f;

            for (int x = 0; x < frameWidth; x++)
            {
                const float xCoord = (float)(x / (0.5 * frameWidth)) - 1.0f;

                if ((yCoord >= -1.0f && yCoord <= 0.0f && xCoord >= -1.0f && xCoord <= 0.0f) ||
                    (yCoord > 0.0f && yCoord <= 1.0f && xCoord > 0.0f && xCoord < 1.0f))
                    referenceFrame.getLevel(0).setPixel(tcu::Vec4(0.0f, 1.0f, 0.0f, 1.0f), x, y);
            }
        }

        const vk::VkOffset3D zeroOffset = {0, 0, 0};
        const tcu::ConstPixelBufferAccess renderedFrame =
            m_colorTargetImage->readSurface(queue, m_context.getDefaultAllocator(), vk::VK_IMAGE_LAYOUT_GENERAL,
                                            zeroOffset, WIDTH, HEIGHT, vk::VK_IMAGE_ASPECT_COLOR_BIT);

        if (!tcu::fuzzyCompare(log, "Result", "Image comparison result", referenceFrame.getLevel(0), renderedFrame,
                               0.05f, tcu::COMPARE_LOG_RESULT))
        {
            return tcu::TestStatus(QP_TEST_RESULT_FAIL, "Image verification failed");
        }

        return tcu::TestStatus(QP_TEST_RESULT_PASS, "Image verification passed");
    }
};

class StatePersistenceTestInstance : public DynamicStateBaseClass
{
protected:
    vk::GraphicsPipelineWrapper m_pipelineAdditional;

public:
    StatePersistenceTestInstance(Context &context, vk::PipelineConstructionType pipelineConstructionType,
                                 const ShaderMap &shaders)
        : DynamicStateBaseClass(context, pipelineConstructionType, shaders.at(glu::SHADERTYPE_VERTEX),
                                shaders.at(glu::SHADERTYPE_FRAGMENT), shaders.at(glu::SHADERTYPE_MESH))
        , m_pipelineAdditional(context.getInstanceInterface(), context.getDeviceInterface(),
                               context.getPhysicalDevice(), context.getDevice(), context.getDeviceExtensions(),
                               pipelineConstructionType)
    {
        // This test does not make sense for mesh shader variants.
        DE_ASSERT(!m_isMesh);

        m_data.push_back(PositionColorVertex(tcu::Vec4(-1.0f, 1.0f, 1.0f, 1.0f), tcu::RGBA::green().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(1.0f, 1.0f, 1.0f, 1.0f), tcu::RGBA::green().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(-1.0f, -1.0f, 1.0f, 1.0f), tcu::RGBA::green().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(1.0f, -1.0f, 1.0f, 1.0f), tcu::RGBA::green().toVec()));

        m_data.push_back(PositionColorVertex(tcu::Vec4(-1.0f, 1.0f, 1.0f, 1.0f), tcu::RGBA::blue().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(1.0f, 1.0f, 1.0f, 1.0f), tcu::RGBA::blue().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(-1.0f, -1.0f, 1.0f, 1.0f), tcu::RGBA::blue().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(-1.0f, -1.0f, 1.0f, 1.0f), tcu::RGBA::blue().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(1.0f, 1.0f, 1.0f, 1.0f), tcu::RGBA::blue().toVec()));
        m_data.push_back(PositionColorVertex(tcu::Vec4(1.0f, -1.0f, 1.0f, 1.0f), tcu::RGBA::blue().toVec()));

        DynamicStateBaseClass::initialize();
    }
    virtual void initPipeline(const vk::VkDevice device)
    {
        const vk::ShaderWrapper vs(
            vk::ShaderWrapper(m_vk, device, m_context.getBinaryCollection().get(m_vertexShaderName), 0));
        const vk::ShaderWrapper fs(
            vk::ShaderWrapper(m_vk, device, m_context.getBinaryCollection().get(m_fragmentShaderName), 0));
        std::vector<vk::VkViewport> viewports{{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}};
        std::vector<vk::VkRect2D> scissors{{{0u, 0u}, {0u, 0u}}};

        const PipelineCreateInfo::ColorBlendState::Attachment attachmentState;
        const PipelineCreateInfo::ColorBlendState colorBlendState(
            1, static_cast<const vk::VkPipelineColorBlendAttachmentState *>(&attachmentState));
        const PipelineCreateInfo::RasterizerState rasterizerState;
        const PipelineCreateInfo::DepthStencilState depthStencilState;
        const PipelineCreateInfo::DynamicState dynamicState;

        m_pipeline.setDefaultTopology(vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
            .setDynamicState(static_cast<const vk::VkPipelineDynamicStateCreateInfo *>(&dynamicState))
            .setDefaultMultisampleState()
            .setupVertexInputState(&m_vertexInputState)
            .setupPreRasterizationShaderState(
                viewports, scissors, m_pipelineLayout, *m_renderPass, 0u, vs,
                static_cast<const vk::VkPipelineRasterizationStateCreateInfo *>(&rasterizerState))
            .setupFragmentShaderState(
                m_pipelineLayout, *m_renderPass, 0u, fs,
                static_cast<const vk::VkPipelineDepthStencilStateCreateInfo *>(&depthStencilState))
            .setupFragmentOutputState(*m_renderPass, 0u,
                                      static_cast<const vk::VkPipelineColorBlendStateCreateInfo *>(&colorBlendState))
            .setMonolithicPipelineLayout(m_pipelineLayout)
            .buildPipeline();

        m_pipelineAdditional.setDefaultTopology(vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
            .setDynamicState(static_cast<const vk::VkPipelineDynamicStateCreateInfo *>(&dynamicState))
            .setDefaultMultisampleState()
            .setupVertexInputState(&m_vertexInputState)
            .setupPreRasterizationShaderState(
                viewports, scissors, m_pipelineLayout, *m_renderPass, 0u, vs,
                static_cast<const vk::VkPipelineRasterizationStateCreateInfo *>(&rasterizerState))
            .setupFragmentShaderState(
                m_pipelineLayout, *m_renderPass, 0u, fs,
                static_cast<const vk::VkPipelineDepthStencilStateCreateInfo *>(&depthStencilState))
            .setupFragmentOutputState(*m_renderPass, 0u,
                                      static_cast<const vk::VkPipelineColorBlendStateCreateInfo *>(&colorBlendState))
            .setMonolithicPipelineLayout(m_pipelineLayout)
            .buildPipeline();
    }

    virtual tcu::TestStatus iterate(void)
    {
        tcu::TestLog &log         = m_context.getTestContext().getLog();
        const vk::VkQueue queue   = m_context.getUniversalQueue();
        const vk::VkDevice device = m_context.getDevice();

        beginRenderPass();

        // bind states here
        const vk::VkViewport viewport = {0.0f, 0.0f, (float)WIDTH, (float)HEIGHT, 0.0f, 0.0f};
        const vk::VkRect2D scissor_1  = {{0, 0}, {WIDTH / 2, HEIGHT / 2}};
        const vk::VkRect2D scissor_2  = {{WIDTH / 2, HEIGHT / 2}, {WIDTH / 2, HEIGHT / 2}};

        setDynamicRasterizationState();
        setDynamicBlendState();
        setDynamicDepthStencilState();

        m_pipeline.bind(*m_cmdBuffer);

        const vk::VkDeviceSize vertexBufferOffset = 0;
        const vk::VkBuffer vertexBuffer           = m_vertexBuffer->object();
        m_vk.cmdBindVertexBuffers(*m_cmdBuffer, 0, 1, &vertexBuffer, &vertexBufferOffset);

        // bind first state
        setDynamicViewportState(1, &viewport, &scissor_1);
        // draw quad using vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP
        m_vk.cmdDraw(*m_cmdBuffer, 4, 1, 0, 0);

        m_pipelineAdditional.bind(*m_cmdBuffer);

        // bind second state
        setDynamicViewportState(1, &viewport, &scissor_2);
        // draw quad using vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
        m_vk.cmdDraw(*m_cmdBuffer, 6, 1, 4, 0);

        m_renderPass.end(m_vk, *m_cmdBuffer);
        endCommandBuffer(m_vk, *m_cmdBuffer);

        submitCommandsAndWait(m_vk, device, queue, m_cmdBuffer.get());

        //validation
        tcu::Texture2D referenceFrame(vk::mapVkFormat(m_colorAttachmentFormat), (int)(0.5f + static_cast<float>(WIDTH)),
                                      (int)(0.5f + static_cast<float>(HEIGHT)));
        referenceFrame.allocLevel(0);

        const int32_t frameWidth  = referenceFrame.getWidth();
        const int32_t frameHeight = referenceFrame.getHeight();

        tcu::clear(referenceFrame.getLevel(0), tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f));

        for (int y = 0; y < frameHeight; y++)
        {
            const float yCoord = (float)(y / (0.5 * frameHeight)) - 1.0f;

            for (int x = 0; x < frameWidth; x++)
            {
                const float xCoord = (float)(x / (0.5 * frameWidth)) - 1.0f;

                if (yCoord >= -1.0f && yCoord <= 0.0f && xCoord >= -1.0f && xCoord <= 0.0f)
                    referenceFrame.getLevel(0).setPixel(tcu::Vec4(0.0f, 1.0f, 0.0f, 1.0f), x, y);
                else if (yCoord > 0.0f && yCoord <= 1.0f && xCoord > 0.0f && xCoord < 1.0f)
                    referenceFrame.getLevel(0).setPixel(tcu::Vec4(0.0f, 0.0f, 1.0f, 1.0f), x, y);
            }
        }

        const vk::VkOffset3D zeroOffset = {0, 0, 0};
        const tcu::ConstPixelBufferAccess renderedFrame =
            m_colorTargetImage->readSurface(queue, m_context.getDefaultAllocator(), vk::VK_IMAGE_LAYOUT_GENERAL,
                                            zeroOffset, WIDTH, HEIGHT, vk::VK_IMAGE_ASPECT_COLOR_BIT);

        if (!tcu::fuzzyCompare(log, "Result", "Image comparison result", referenceFrame.getLevel(0), renderedFrame,
                               0.05f, tcu::COMPARE_LOG_RESULT))
        {
            return tcu::TestStatus(QP_TEST_RESULT_FAIL, "Image verification failed");
        }

        return tcu::TestStatus(QP_TEST_RESULT_PASS, "Image verification passed");
    }
};

#ifndef CTS_USES_VULKANSC
void checkMeshShaderSupport(Context &context)
{
    context.requireDeviceFunctionality("VK_EXT_mesh_shader");
}
#endif // CTS_USES_VULKANSC

void checkNothing(Context &)
{
}

void initStaticStencilMaskZeroPrograms(vk::SourceCollections &dst, vk::PipelineConstructionType)
{
    std::ostringstream vert;
    vert << "#version 460\n"
         << "layout (location=0) in vec4 inPos;\n"
         << "layout (location=1) in vec4 inColor;\n"
         << "layout (location=0) out vec4 outColor;\n"
         << "void main (void) {\n"
         << "    gl_Position = inPos;\n"
         << "    outColor = inColor;\n"
         << "}\n";
    dst.glslSources.add("vert") << glu::VertexSource(vert.str());

    // Fragment shader such that it will actually discard all fragments.
    std::ostringstream frag;
    frag << "#version 460\n"
         << "layout (location=0) in vec4 inColor;\n"
         << "layout (location=0) out vec4 outColor;\n"
         << "void main (void) {\n"
         << "    if (inColor == vec4(0.0, 0.0, 1.0, 1.0)) {\n"
         << "        discard;\n"
         << "    }\n"
         << "    outColor = inColor;\n"
         << "}\n";
    dst.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

void checkStaticStencilMaskZeroSupport(vkt::Context &context, vk::PipelineConstructionType pipelineConstructionType)
{
    const auto &vki           = context.getInstanceInterface();
    const auto physicalDevice = context.getPhysicalDevice();

    checkPipelineConstructionRequirements(vki, physicalDevice, pipelineConstructionType);
}

// Find a suitable format for the depth/stencil buffer.
vk::VkFormat chooseDepthStencilFormat(const vk::InstanceInterface &vki, vk::VkPhysicalDevice physDev)
{
    // The spec mandates support for one of these two formats.
    const vk::VkFormat candidates[] = {vk::VK_FORMAT_D32_SFLOAT_S8_UINT, vk::VK_FORMAT_D24_UNORM_S8_UINT};

    for (const auto &format : candidates)
    {
        const auto properties = getPhysicalDeviceFormatProperties(vki, physDev, format);
        if ((properties.optimalTilingFeatures & vk::VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0u)
            return format;
    }

    TCU_FAIL("No suitable depth/stencil format found");
    return vk::VK_FORMAT_UNDEFINED; // Unreachable.
}

// On some implementations, when the static state is 0, the pipeline is created
// such that it is unable to avoid writing to stencil when a pixel is discarded.
tcu::TestStatus staticStencilMaskZeroProgramsTest(Context &context,
                                                  vk::PipelineConstructionType pipelineConstructionType)
{
    const auto &ctx = context.getContextCommonData();
    const tcu::IVec3 fbExtent(1, 1, 1);
    const auto pixelCount  = fbExtent.x() * fbExtent.y() * fbExtent.z();
    const auto vkExtent    = vk::makeExtent3D(fbExtent);
    const auto fbFormat    = vk::VK_FORMAT_R8G8B8A8_UNORM;
    const auto tcuFormat   = mapVkFormat(fbFormat);
    const auto fbUsage     = (vk::VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    const auto dsFormat    = chooseDepthStencilFormat(ctx.vki, ctx.physicalDevice);
    const auto depthFormat = vk::getDepthCopyFormat(dsFormat);
    const auto stencilFmt  = vk::getStencilCopyFormat(dsFormat);
    const auto dsUsage     = (vk::VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    const tcu::Vec4 clearColor(0.0f, 0.0f, 0.0f, 1.0f);
    const float clearDepth    = 1.0f;
    const uint32_t clearStenc = 0u;
    const tcu::Vec4 geomColor(0.0f, 0.0f, 1.0f, 1.0f); // Must match frag shader discard color.
    const tcu::Vec4 threshold(0.0f, 0.0f, 0.0f, 0.0f); // When using 0 and 1 only, we expect exact results.
    const auto colorSRR = vk::makeImageSubresourceRange(vk::VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const auto dsSRR = vk::makeImageSubresourceRange((vk::VK_IMAGE_ASPECT_DEPTH_BIT | vk::VK_IMAGE_ASPECT_STENCIL_BIT),
                                                     0u, 1u, 0u, 1u);
    const auto colorSRL   = vk::makeImageSubresourceLayers(vk::VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const auto depthSRL   = vk::makeImageSubresourceLayers(vk::VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 0u, 1u);
    const auto stencilSRL = vk::makeImageSubresourceLayers(vk::VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 0u, 1u);

    // Color buffer with verification buffer.
    vk::ImageWithBuffer colorBuffer(ctx.vkd, ctx.device, ctx.allocator, vkExtent, fbFormat, fbUsage,
                                    vk::VK_IMAGE_TYPE_2D);

    // Depth/stencil buffer.
    const vk::VkImageCreateInfo dsCreateInfo = {
        vk::VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                 // const void* pNext;
        0u,                                      // VkImageCreateFlags flags;
        vk::VK_IMAGE_TYPE_2D,                    // VkImageType imageType;
        dsFormat,                                // VkFormat format;
        vkExtent,                                // VkExtent3D extent;
        1u,                                      // uint32_t mipLevels;
        1u,                                      // uint32_t arrayLayers;
        vk::VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits samples;
        vk::VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling tiling;
        dsUsage,                                 // VkImageUsageFlags usage;
        vk::VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode sharingMode;
        0u,                                      // uint32_t queueFamilyIndexCount;
        nullptr,                                 // const uint32_t* pQueueFamilyIndices;
        vk::VK_IMAGE_LAYOUT_UNDEFINED,           // VkImageLayout initialLayout;
    };
    vk::ImageWithMemory dsBuffer(ctx.vkd, ctx.device, ctx.allocator, dsCreateInfo, vk::MemoryRequirement::Any);
    const auto dsImageView =
        vk::makeImageView(ctx.vkd, ctx.device, dsBuffer.get(), vk::VK_IMAGE_VIEW_TYPE_2D, dsFormat, dsSRR);

    // Verification buffers for depth and stencil.
    const auto depthVerifBufferSize = static_cast<vk::VkDeviceSize>(tcu::getPixelSize(depthFormat) * pixelCount);
    const auto depthVerifBufferInfo =
        vk::makeBufferCreateInfo(depthVerifBufferSize, vk::VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    vk::BufferWithMemory depthVerifBuffer(ctx.vkd, ctx.device, ctx.allocator, depthVerifBufferInfo,
                                          vk::MemoryRequirement::HostVisible);

    const auto stencilVerifBufferSize = static_cast<vk::VkDeviceSize>(tcu::getPixelSize(stencilFmt) * pixelCount);
    const auto stencilVerifBufferInfo =
        vk::makeBufferCreateInfo(stencilVerifBufferSize, vk::VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    vk::BufferWithMemory stencilVerifBuffer(ctx.vkd, ctx.device, ctx.allocator, stencilVerifBufferInfo,
                                            vk::MemoryRequirement::HostVisible);

    // Vertices.
    const std::vector<PositionColorVertex> vertices{
        PositionColorVertex(tcu::Vec4(-1.0f, -1.0f, 0.0f, 1.0f), geomColor),
        PositionColorVertex(tcu::Vec4(-1.0f, 3.0f, 0.0f, 1.0f), geomColor),
        PositionColorVertex(tcu::Vec4(3.0f, -1.0f, 0.0f, 1.0f), geomColor),
    };

    // Vertex buffer
    const auto vbSize = static_cast<vk::VkDeviceSize>(de::dataSize(vertices));
    const auto vbInfo = vk::makeBufferCreateInfo(vbSize, vk::VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    vk::BufferWithMemory vertexBuffer(ctx.vkd, ctx.device, ctx.allocator, vbInfo, vk::MemoryRequirement::HostVisible);
    const auto vbAlloc  = vertexBuffer.getAllocation();
    void *vbData        = vbAlloc.getHostPtr();
    const auto vbOffset = static_cast<vk::VkDeviceSize>(0);

    std::memcpy(vbData, de::dataOrNull(vertices), de::dataSize(vertices));
    flushAlloc(ctx.vkd, ctx.device, vbAlloc); // strictly speaking, not needed.

    const std::vector<vk::VkImage> framebufferImages{
        colorBuffer.getImage(),
        dsBuffer.get(),
    };

    const std::vector<vk::VkImageView> framebufferViews{
        colorBuffer.getImageView(),
        dsImageView.get(),
    };

    const auto pipelineLayout = vk::PipelineLayoutWrapper(pipelineConstructionType, ctx.vkd, ctx.device);
    auto renderPass = vk::RenderPassWrapper(pipelineConstructionType, ctx.vkd, ctx.device, fbFormat, dsFormat);

    DE_ASSERT(framebufferImages.size() == framebufferViews.size());
    renderPass.createFramebuffer(ctx.vkd, ctx.device, de::sizeU32(framebufferViews), de::dataOrNull(framebufferImages),
                                 de::dataOrNull(framebufferViews), vkExtent.width, vkExtent.height);

    // Modules.
    const auto &binaries  = context.getBinaryCollection();
    const auto vertModule = vk::ShaderWrapper(ctx.vkd, ctx.device, binaries.get("vert"));
    const auto fragModule = vk::ShaderWrapper(ctx.vkd, ctx.device, binaries.get("frag"));

    const std::vector<vk::VkViewport> viewports(1u, makeViewport(vkExtent));
    const std::vector<vk::VkRect2D> scissors(1u, makeRect2D(vkExtent));

    const auto stencilStaticWriteMask =
        0u; // This is key for this test and what was causing issues in some implementations.
    const auto stencilDynamicWriteMask = 0xFFu;

    const std::vector<vk::VkDynamicState> dynamicStates{vk::VK_DYNAMIC_STATE_STENCIL_WRITE_MASK};

    // The stencil op state is such that it will overwrite the stencil value for all non-discarded fragments.
    // However, the fragment shader should discard all fragments.
    const auto stencilOpState =
        vk::makeStencilOpState(vk::VK_STENCIL_OP_REPLACE, vk::VK_STENCIL_OP_REPLACE, vk::VK_STENCIL_OP_REPLACE,
                               vk::VK_COMPARE_OP_ALWAYS, 0xFFu, stencilStaticWriteMask, 0xFFu);

    const auto vtxBindingDesc = vk::makeVertexInputBindingDescription(
        0u, static_cast<uint32_t>(sizeof(PositionColorVertex)), vk::VK_VERTEX_INPUT_RATE_VERTEX);

    const std::vector<vk::VkVertexInputAttributeDescription> vtxAttributes{
        vk::makeVertexInputAttributeDescription(0u, 0u, vk::VK_FORMAT_R32G32B32A32_SFLOAT,
                                                static_cast<uint32_t>(offsetof(PositionColorVertex, position))),
        vk::makeVertexInputAttributeDescription(1u, 0u, vk::VK_FORMAT_R32G32B32A32_SFLOAT,
                                                static_cast<uint32_t>(offsetof(PositionColorVertex, color))),
    };

    const vk::VkPipelineVertexInputStateCreateInfo vertexInputStateCreateInfo = {
        vk::VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                       // const void* pNext;
        0u,                                                            // VkPipelineVertexInputStateCreateFlags flags;
        1u,                                                            // uint32_t vertexBindingDescriptionCount;
        &vtxBindingDesc,               // const VkVertexInputBindingDescription* pVertexBindingDescriptions;
        de::sizeU32(vtxAttributes),    // uint32_t vertexAttributeDescriptionCount;
        de::dataOrNull(vtxAttributes), // const VkVertexInputAttributeDescription* pVertexAttributeDescriptions;
    };

    const vk::VkPipelineDepthStencilStateCreateInfo depthStencilState = {
        vk::VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                        // const void* pNext;
        0u,                                                             // VkPipelineDepthStencilStateCreateFlags flags;
        VK_FALSE,                                                       // VkBool32 depthTestEnable;
        VK_TRUE,                                                        // VkBool32 depthWriteEnable;
        vk::VK_COMPARE_OP_LESS,                                         // VkCompareOp depthCompareOp;
        VK_FALSE,                                                       // VkBool32 depthBoundsTestEnable;
        VK_TRUE,                                                        // VkBool32 stencilTestEnable;
        stencilOpState,                                                 // VkStencilOpState front;
        stencilOpState,                                                 // VkStencilOpState back;
        0.0f,                                                           // float minDepthBounds;
        1.0f,                                                           // float maxDepthBounds;
    };

    const vk::VkPipelineDynamicStateCreateInfo dynamicStateInfo = {
        vk::VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                  // const void* pNext;
        0u,                                                       // VkPipelineDynamicStateCreateFlags flags;
        de::sizeU32(dynamicStates),                               // uint32_t dynamicStateCount;
        de::dataOrNull(dynamicStates),                            // const VkDynamicState* pDynamicStates;
    };

    vk::GraphicsPipelineWrapper pipeline(ctx.vki, ctx.vkd, ctx.physicalDevice, ctx.device,
                                         context.getDeviceExtensions(), pipelineConstructionType);
    pipeline.setDefaultTopology(vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
        .setDefaultMultisampleState()
        .setDefaultRasterizationState()
        .setDefaultColorBlendState()
        .setDynamicState(&dynamicStateInfo)
        .setupVertexInputState(&vertexInputStateCreateInfo)
        .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, *renderPass, 0u, vertModule)
        .setupFragmentShaderState(pipelineLayout, *renderPass, 0u, fragModule, &depthStencilState)
        .setupFragmentOutputState(*renderPass)
        .setMonolithicPipelineLayout(pipelineLayout)
        .buildPipeline();

    vk::CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    const std::vector<vk::VkClearValue> clearValues{
        vk::makeClearValueColor(clearColor),
        vk::makeClearValueDepthStencil(clearDepth, clearStenc),
    };

    beginCommandBuffer(ctx.vkd, cmdBuffer);
    renderPass.begin(ctx.vkd, cmdBuffer, scissors.at(0u), de::sizeU32(clearValues), de::dataOrNull(clearValues));
    ctx.vkd.cmdBindVertexBuffers(cmdBuffer, 0u, 1u, &vertexBuffer.get(), &vbOffset);
    pipeline.bind(cmdBuffer);
    ctx.vkd.cmdSetStencilWriteMask(cmdBuffer, vk::VK_STENCIL_FACE_FRONT_AND_BACK,
                                   stencilDynamicWriteMask); // Write every value.
    ctx.vkd.cmdDraw(cmdBuffer, de::sizeU32(vertices), 1u, 0u, 0u);
    renderPass.end(ctx.vkd, cmdBuffer);
    {
        // Insert barriers and copy images to the different verification buffers.
        const std::vector<vk::VkImageMemoryBarrier> imageBarriers{
            // Color barrier.
            vk::makeImageMemoryBarrier(vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, vk::VK_ACCESS_TRANSFER_READ_BIT,
                                       vk::VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                       vk::VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, colorBuffer.getImage(), colorSRR),
            // Depth/stencil barrier.
            vk::makeImageMemoryBarrier(vk::VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                                       vk::VK_ACCESS_TRANSFER_READ_BIT,
                                       vk::VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                       vk::VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dsBuffer.get(), dsSRR),
        };
        const auto srcPipelineStages =
            (vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | vk::VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
             vk::VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT);

        ctx.vkd.cmdPipelineBarrier(cmdBuffer, srcPipelineStages, vk::VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr,
                                   0u, nullptr, de::sizeU32(imageBarriers), de::dataOrNull(imageBarriers));

        const auto colorRegion = vk::makeBufferImageCopy(vkExtent, colorSRL);
        ctx.vkd.cmdCopyImageToBuffer(cmdBuffer, colorBuffer.getImage(), vk::VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                     colorBuffer.getBuffer(), 1u, &colorRegion);

        const auto depthRegion = vk::makeBufferImageCopy(vkExtent, depthSRL);
        ctx.vkd.cmdCopyImageToBuffer(cmdBuffer, dsBuffer.get(), vk::VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                     depthVerifBuffer.get(), 1u, &depthRegion);

        const auto stencilRegion = vk::makeBufferImageCopy(vkExtent, stencilSRL);
        ctx.vkd.cmdCopyImageToBuffer(cmdBuffer, dsBuffer.get(), vk::VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                     stencilVerifBuffer.get(), 1u, &stencilRegion);
    }
    {
        // Transfer to host sync barrier.
        const auto transfer2Host = vk::makeMemoryBarrier(vk::VK_ACCESS_TRANSFER_WRITE_BIT, vk::VK_ACCESS_HOST_READ_BIT);
        ctx.vkd.cmdPipelineBarrier(cmdBuffer, vk::VK_PIPELINE_STAGE_TRANSFER_BIT, vk::VK_PIPELINE_STAGE_HOST_BIT, 0u,
                                   1u, &transfer2Host, 0u, nullptr, 0u, nullptr);
    }
    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    auto &log = context.getTestContext().getLog();

    // Verify color output.
    vk::invalidateAlloc(ctx.vkd, ctx.device, colorBuffer.getBufferAllocation());
    tcu::PixelBufferAccess resColorAccess(tcuFormat, fbExtent, colorBuffer.getBufferAllocation().getHostPtr());

    tcu::TextureLevel refColorLevel(tcuFormat, fbExtent.x(), fbExtent.y());
    auto refColorAccess = refColorLevel.getAccess();
    tcu::clear(refColorAccess, clearColor); // All fragments should have been discarded.

    if (!tcu::floatThresholdCompare(log, "ColorResult", "", refColorAccess, resColorAccess, threshold,
                                    tcu::COMPARE_LOG_ON_ERROR))
        return tcu::TestStatus::fail("Unexpected color in result buffer; check log for details");

    // Verify depth.
    vk::invalidateAlloc(ctx.vkd, ctx.device, depthVerifBuffer.getAllocation());
    tcu::PixelBufferAccess resDepthAccess(depthFormat, fbExtent, depthVerifBuffer.getAllocation().getHostPtr());

    tcu::TextureLevel refDepthLevel(depthFormat, fbExtent.x(), fbExtent.y());
    auto refDepthAccess = refDepthLevel.getAccess();
    tcu::clearDepth(refDepthAccess, clearDepth); // All fragments should have been discarded.

    if (!tcu::dsThresholdCompare(log, "DepthResult", "", refDepthAccess, resDepthAccess, 0.0f,
                                 tcu::COMPARE_LOG_ON_ERROR))
        return tcu::TestStatus::fail("Unexpected depth in result buffer; check log for details");

    // Verify stencil.
    vk::invalidateAlloc(ctx.vkd, ctx.device, stencilVerifBuffer.getAllocation());
    tcu::PixelBufferAccess resStencilAccess(stencilFmt, fbExtent, stencilVerifBuffer.getAllocation().getHostPtr());

    tcu::TextureLevel refStencilLevel(stencilFmt, fbExtent.x(), fbExtent.y());
    auto refStencilAccess = refStencilLevel.getAccess();
    tcu::clearStencil(refStencilAccess, static_cast<int>(clearStenc)); // All fragments should have been discarded.

    if (!tcu::dsThresholdCompare(log, "StencilResult", "", refStencilAccess, resStencilAccess, 0.0f,
                                 tcu::COMPARE_LOG_ON_ERROR))
        return tcu::TestStatus::fail("Unexpected stencil value in result buffer; check log for details");

    return tcu::TestStatus::pass("Pass");
}

void initDoubleBindPrograms(vk::SourceCollections &dst)
{
    std::ostringstream vert;
    vert << "#version 460\n"
         << "const vec4 vertices[] = vec4[](\n"
         << "    vec4(-1.0, -1.0, 0.0, 1.0),\n"
         << "    vec4(-1.0,  3.0, 0.0, 1.0),\n"
         << "    vec4( 3.0, -1.0, 0.0, 1.0)\n"
         << ");\n"
         << "void main (void) {\n"
         << "    gl_Position = vertices[gl_VertexIndex % 3];\n"
         << "}\n";
    dst.glslSources.add("vert") << glu::VertexSource(vert.str());

    std::ostringstream frag;
    frag << "#version 460\n"
         << "layout (location=0) out vec4 outColor;\n"
         << "void main (void) {\n"
         << "    outColor = vec4(0.0f, 0.0f, 1.0f, 1.0f);\n"
         << "}\n";
    dst.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

// The test does:
// - bind pipeline with some static state.
// - set state command for that static state (to a bad value).
// - bind the same pipeline again.
// - draw.
// - verify the good value has been used.
// In this case, the bad state and value will be the scissor, but the pipeline will also have a dynamic viewport.
tcu::TestStatus doubleBindTest(Context &context)
{
    const auto &ctx = context.getContextCommonData();
    const tcu::IVec3 fbExtent(2, 2, 1);
    const auto vkExtent  = vk::makeExtent3D(fbExtent);
    const auto fbFormat  = vk::VK_FORMAT_R8G8B8A8_UNORM;
    const auto tcuFormat = mapVkFormat(fbFormat);
    const auto fbUsage   = (vk::VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    const tcu::Vec4 clearColor(0.0f, 0.0f, 0.0f, 1.0f);
    const tcu::Vec4 geomColor(0.0f, 0.0f, 1.0f, 1.0f); // Must match frag shader.
    const tcu::Vec4 threshold(0.0f, 0.0f, 0.0f, 0.0f); // When using 0 and 1 only, we expect exact results.
    const auto bindPoint = vk::VK_PIPELINE_BIND_POINT_GRAPHICS;

    // Color buffer with verification buffer.
    vk::ImageWithBuffer colorBuffer(ctx.vkd, ctx.device, ctx.allocator, vkExtent, fbFormat, fbUsage,
                                    vk::VK_IMAGE_TYPE_2D);

    const auto pipelineLayout = makePipelineLayout(ctx.vkd, ctx.device);
    const auto renderPass     = makeRenderPass(ctx.vkd, ctx.device, fbFormat);
    const auto framebuffer =
        makeFramebuffer(ctx.vkd, ctx.device, *renderPass, colorBuffer.getImageView(), vkExtent.width, vkExtent.height);

    // Modules.
    const auto &binaries  = context.getBinaryCollection();
    const auto vertModule = createShaderModule(ctx.vkd, ctx.device, binaries.get("vert"));
    const auto fragModule = createShaderModule(ctx.vkd, ctx.device, binaries.get("frag"));

    const std::vector<vk::VkDynamicState> dynamicStates{
        vk::VK_DYNAMIC_STATE_VIEWPORT,
    };

    const vk::VkPipelineDynamicStateCreateInfo dynamicStateCreateInfo = {
        vk::VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                  // const void* pNext;
        0u,                                                       // VkPipelineDynamicStateCreateFlags flags;
        de::sizeU32(dynamicStates),                               // uint32_t dynamicStateCount;
        de::dataOrNull(dynamicStates),                            // const VkDynamicState* pDynamicStates;
    };

    const auto goodViewport = makeViewport(vkExtent);
    const auto goodScissor  = vk::makeRect2D(vkExtent);
    const auto badViewport  = vk::makeViewport(1u, 1u); // Needs to be smaller than the framebuffer.
    const auto badScissor   = vk::makeRect2D(1u, 1u);   // Needs to be smaller than the framebuffer.

    const std::vector<vk::VkViewport> staticViewports(1u, badViewport);
    const std::vector<vk::VkRect2D> staticScissors(1u, goodScissor);

    const vk::VkPipelineVertexInputStateCreateInfo vertexInputStateCreateInfo = vk::initVulkanStructure();

    const auto pipeline = makeGraphicsPipeline(
        ctx.vkd, ctx.device, *pipelineLayout, *vertModule, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, *fragModule,
        *renderPass, staticViewports, staticScissors, vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0u, 0u,
        &vertexInputStateCreateInfo, nullptr, nullptr, nullptr, nullptr, &dynamicStateCreateInfo);

    vk::CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    beginCommandBuffer(ctx.vkd, cmdBuffer);
    beginRenderPass(ctx.vkd, cmdBuffer, *renderPass, *framebuffer, goodScissor, clearColor);
    ctx.vkd.cmdBindPipeline(cmdBuffer, bindPoint, *pipeline);
    ctx.vkd.cmdSetScissor(cmdBuffer, 0u, 1u, &badScissor); // This should not be taken into account.
    ctx.vkd.cmdBindPipeline(cmdBuffer, bindPoint, *pipeline);
    ctx.vkd.cmdSetViewport(cmdBuffer, 0u, 1u, &goodViewport); // The static one was bad too.
    ctx.vkd.cmdDraw(cmdBuffer, 3u, 1u, 0u, 0u);
    endRenderPass(ctx.vkd, cmdBuffer);
    copyImageToBuffer(ctx.vkd, cmdBuffer, colorBuffer.getImage(), colorBuffer.getBuffer(), fbExtent.swizzle(0, 1),
                      vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, vk::VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 1u,
                      vk::VK_IMAGE_ASPECT_COLOR_BIT, vk::VK_IMAGE_ASPECT_COLOR_BIT,
                      vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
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

    return tcu::TestStatus::pass("Pass");
}

// States checked by the rebind tests.
enum class RebindState
{
    DEPTH_WRITE_ENABLE = 0,
    STENCIL_WRITE_MASK,
    DEPTH_TEST_ENABLE,
    DEPTH_COMPARE_OP,
    STENCIL_TEST_ENABLE,
    STENCIL_OP,
    CULL_MODE,
};

struct RebindParams
{
    RebindState state;
    vk::PipelineConstructionType pipelineConstructionType;
};

void checkRebindSupport(Context &context, RebindParams params)
{
    checkPipelineConstructionRequirements(context.getInstanceInterface(), context.getPhysicalDevice(),
                                          params.pipelineConstructionType);

    // VK_DYNAMIC_STATE_STENCIL_WRITE_MASK is core 1.0; the others need extendedDynamicState (core in 1.3).
    if (params.state != RebindState::STENCIL_WRITE_MASK)
    {
        context.requireDeviceFunctionality("VK_EXT_extended_dynamic_state");
        if (!context.getExtendedDynamicStateFeaturesEXT().extendedDynamicState)
            TCU_THROW(NotSupportedError, "extendedDynamicState not supported");
    }
}

void initRebindPrograms(vk::SourceCollections &dst, RebindParams)
{
    // Full-screen triangle at depth 0.75. The static scissor of each pipeline selects one quadrant.
    dst.glslSources.add("vert") << glu::VertexSource("#version 460\n"
                                                     "void main (void) {\n"
                                                     "    const vec2 pos = vec2(float((gl_VertexIndex << 1) & 2), "
                                                     "float(gl_VertexIndex & 2));\n"
                                                     "    gl_Position = vec4(pos * 2.0 - 1.0, 0.75, 1.0);\n"
                                                     "}\n");
    dst.glslSources.add("frag") << glu::FragmentSource("#version 460\n"
                                                       "layout (location=0) out vec4 outColor;\n"
                                                       "void main (void) {\n"
                                                       "    outColor = vec4(0.0, 0.0, 1.0, 1.0);\n"
                                                       "}\n");
}

// Checks that a dynamic state survives binding another pipeline that also declares it dynamic.
//
// Per the spec, binding a pipeline only overwrites state that the pipeline declares static. State declared dynamic
// keeps the value last set with vkCmdSet*, and the value in the pipeline create info is ignored. The bug being caught
// is a driver that falls back to that ignored create-info ("static") value after such a rebind. Unlike
// state_persistence (which binds a second all-dynamic pipeline over Vulkan 1.0 dynamic states), rebind_* gives the
// second pipeline a static create-info value that opposes the dynamic value in both directions (0 vs non-zero and
// non-zero vs 0) and covers VK_EXT_extended_dynamic_state enables and ops.
//
// The 4x4 framebuffer is split into four 2x2 quadrants, each drawn by its own pipeline. Every pipeline declares the
// tested state dynamic, and its static scissor limits the full-screen triangle to its own quadrant:
//
//                     left column                     right column
//                     static value: 0                 static value: non-zero
//                     dynamic value: non-zero         dynamic value: 0
//                   +-------------------------------+-------------------------------+
//   top quadrant    | bind, vkCmdSet*, draw         | bind, vkCmdSet*, draw         |
//                   +-------------------------------+-------------------------------+
//   bottom quadrant | bind, draw (no vkCmdSet*)     | bind, draw (no vkCmdSet*)     |
//                   +-------------------------------+-------------------------------+
//
// Expected: each column is uniform, because both of its quadrants use the dynamic value. If the bottom quadrant
// differs from the top one, the driver used the rebound pipeline's static value. The two columns cover both
// directions (0 -> non-zero and non-zero -> 0).
tcu::TestStatus rebindTest(Context &context, RebindParams params)
{
    const RebindState state = params.state;
    const auto &ctx         = context.getContextCommonData();
    const tcu::IVec3 fbExtent(4, 4, 1);
    const int half         = fbExtent.x() / 2;
    const auto vkExtent    = vk::makeExtent3D(fbExtent);
    const auto fbFormat    = vk::VK_FORMAT_R8G8B8A8_UNORM;
    const auto tcuFormat   = mapVkFormat(fbFormat);
    const auto dsFormat    = chooseDepthStencilFormat(ctx.vki, ctx.physicalDevice);
    const auto depthFormat = vk::getDepthCopyFormat(dsFormat);
    const auto stencilFmt  = vk::getStencilCopyFormat(dsFormat);
    const auto pixelCount  = static_cast<vk::VkDeviceSize>(fbExtent.x() * fbExtent.y());
    const tcu::Vec4 clearColor(0.0f, 0.0f, 0.0f, 1.0f);
    const tcu::Vec4 geomColor(0.0f, 0.0f, 1.0f, 1.0f); // Must match frag shader.
    const float clearDepth        = 0.5f;
    const float geomDepth         = 0.75f; // Must match vert shader.
    const uint32_t clearStencil   = 0x20u;
    const uint32_t geomStencil    = 0x40u;
    const uint32_t failingStencil = 0x10u; // Reference that does not match clearStencil.
    const auto dsSRR = vk::makeImageSubresourceRange((vk::VK_IMAGE_ASPECT_DEPTH_BIT | vk::VK_IMAGE_ASPECT_STENCIL_BIT),
                                                     0u, 1u, 0u, 1u);

    vk::ImageWithBuffer colorBuffer(ctx.vkd, ctx.device, ctx.allocator, vkExtent, fbFormat,
                                    (vk::VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT),
                                    vk::VK_IMAGE_TYPE_2D);
    vk::VkImageCreateInfo dsCreateInfo = vk::initVulkanStructure();
    dsCreateInfo.imageType             = vk::VK_IMAGE_TYPE_2D;
    dsCreateInfo.format                = dsFormat;
    dsCreateInfo.extent                = vkExtent;
    dsCreateInfo.mipLevels             = 1u;
    dsCreateInfo.arrayLayers           = 1u;
    dsCreateInfo.samples               = vk::VK_SAMPLE_COUNT_1_BIT;
    dsCreateInfo.tiling                = vk::VK_IMAGE_TILING_OPTIMAL;
    dsCreateInfo.usage = (vk::VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    vk::ImageWithMemory dsImage(ctx.vkd, ctx.device, ctx.allocator, dsCreateInfo, vk::MemoryRequirement::Any);
    const auto dsView = vk::makeImageView(ctx.vkd, ctx.device, *dsImage, vk::VK_IMAGE_VIEW_TYPE_2D, dsFormat, dsSRR);
    vk::BufferWithMemory depthBuffer(
        ctx.vkd, ctx.device, ctx.allocator,
        vk::makeBufferCreateInfo(tcu::getPixelSize(depthFormat) * pixelCount, vk::VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        vk::MemoryRequirement::HostVisible);
    vk::BufferWithMemory stencilBuffer(
        ctx.vkd, ctx.device, ctx.allocator,
        vk::makeBufferCreateInfo(tcu::getPixelSize(stencilFmt) * pixelCount, vk::VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        vk::MemoryRequirement::HostVisible);

    const auto renderPass = makeRenderPass(ctx.vkd, ctx.device, fbFormat, dsFormat);
    const std::vector<vk::VkImageView> fbViews{colorBuffer.getImageView(), *dsView};
    const auto framebuffer = makeFramebuffer(ctx.vkd, ctx.device, *renderPass, de::sizeU32(fbViews),
                                             de::dataOrNull(fbViews), vkExtent.width, vkExtent.height);
    const vk::PipelineLayoutWrapper pipelineLayout(params.pipelineConstructionType, ctx.vkd, ctx.device);
    const auto &binaries = context.getBinaryCollection();
    const vk::ShaderWrapper vertModule(ctx.vkd, ctx.device, binaries.get("vert"));
    const vk::ShaderWrapper fragModule(ctx.vkd, ctx.device, binaries.get("frag"));
    const std::vector<vk::VkViewport> viewports(1u, makeViewport(vkExtent));
    const vk::VkPipelineVertexInputStateCreateInfo vertexInputState = vk::initVulkanStructure();

    // Dynamic state, whether the geometry passes with a non-zero [0] or zero [1] dynamic value, and the expected
    // depth/stencil contents of each column.
    vk::VkDynamicState dynamicState = vk::VK_DYNAMIC_STATE_MAX_ENUM;
    bool drawn[2]                   = {true, true};
    float expectedDepth[2]          = {clearDepth, clearDepth};
    uint32_t expectedStencil[2]     = {clearStencil, clearStencil};
    switch (state)
    {
    case RebindState::DEPTH_WRITE_ENABLE:
        dynamicState     = vk::VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE;
        expectedDepth[0] = geomDepth;
        break;
    case RebindState::STENCIL_WRITE_MASK:
        dynamicState       = vk::VK_DYNAMIC_STATE_STENCIL_WRITE_MASK;
        expectedStencil[0] = geomStencil;
        break;
    case RebindState::DEPTH_TEST_ENABLE: // Compare op LESS fails: 0.75 vs 0.5.
        dynamicState = vk::VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE;
        drawn[0]     = false;
        break;
    case RebindState::DEPTH_COMPARE_OP: // ALWAYS vs NEVER.
        dynamicState = vk::VK_DYNAMIC_STATE_DEPTH_COMPARE_OP;
        drawn[1]     = false;
        break;
    case RebindState::STENCIL_TEST_ENABLE: // Compare op EQUAL fails: failingStencil vs clearStencil.
        dynamicState = vk::VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE;
        drawn[0]     = false;
        break;
    case RebindState::STENCIL_OP: // ALWAYS vs NEVER.
        dynamicState = vk::VK_DYNAMIC_STATE_STENCIL_OP;
        drawn[1]     = false;
        break;
    case RebindState::CULL_MODE: // FRONT_AND_BACK vs NONE.
        dynamicState = vk::VK_DYNAMIC_STATE_CULL_MODE;
        drawn[0]     = false;
        break;
    default:
        DE_ASSERT(false);
        break;
    }
    const vk::VkPipelineDynamicStateCreateInfo dynamicStateInfo = {
        vk::VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                  // const void* pNext;
        0u,                                                       // VkPipelineDynamicStateCreateFlags flags;
        1u,                                                       // uint32_t dynamicStateCount;
        &dynamicState,                                            // const VkDynamicState* pDynamicStates;
    };

    // nonZero selects the non-zero value of the state under test (VK_TRUE, write mask 0xFF, VK_COMPARE_OP_ALWAYS,
    // VK_CULL_MODE_FRONT_AND_BACK) instead of its zero value (VK_FALSE, 0, VK_COMPARE_OP_NEVER, VK_CULL_MODE_NONE).
    // makePipeline uses it for the static value (non-zero in the right column) and setState for the dynamic value
    // (non-zero in the left column), so each column tests one direction: 0 -> non-zero and non-zero -> 0.

    // Pipeline with a zero or non-zero static value for the state under test, drawing to one quadrant.
    const auto makePipeline = [&](int row, int col)
    {
        const bool nonZero                                            = (col == 1);
        const bool depthWrite                                         = (state == RebindState::DEPTH_WRITE_ENABLE);
        const bool stencilWrite                                       = (state == RebindState::STENCIL_WRITE_MASK);
        vk::VkPipelineRasterizationStateCreateInfo rasterizationState = vk::initVulkanStructure();
        rasterizationState.cullMode =
            ((state == RebindState::CULL_MODE && nonZero) ? vk::VK_CULL_MODE_FRONT_AND_BACK : vk::VK_CULL_MODE_NONE);
        rasterizationState.lineWidth = 1.0f;

        const auto stencilCompare =
            (state == RebindState::STENCIL_OP ? (nonZero ? vk::VK_COMPARE_OP_ALWAYS : vk::VK_COMPARE_OP_NEVER) :
             state == RebindState::STENCIL_TEST_ENABLE ? vk::VK_COMPARE_OP_EQUAL :
                                                         vk::VK_COMPARE_OP_ALWAYS);
        const auto stencilOpState =
            vk::makeStencilOpState(vk::VK_STENCIL_OP_KEEP, vk::VK_STENCIL_OP_REPLACE, vk::VK_STENCIL_OP_KEEP,
                                   stencilCompare, 0xFFu, ((stencilWrite && nonZero) ? 0xFFu : 0u),
                                   (state == RebindState::STENCIL_TEST_ENABLE ? failingStencil : geomStencil));

        vk::VkPipelineDepthStencilStateCreateInfo depthStencilState = vk::initVulkanStructure();
        depthStencilState.depthTestEnable =
            (state == RebindState::DEPTH_TEST_ENABLE ? nonZero :
                                                       (depthWrite || state == RebindState::DEPTH_COMPARE_OP));
        depthStencilState.depthWriteEnable = (depthWrite && nonZero);
        depthStencilState.depthCompareOp =
            (state == RebindState::DEPTH_TEST_ENABLE ? vk::VK_COMPARE_OP_LESS :
             state == RebindState::DEPTH_COMPARE_OP  ? (nonZero ? vk::VK_COMPARE_OP_ALWAYS : vk::VK_COMPARE_OP_NEVER) :
                                                       vk::VK_COMPARE_OP_ALWAYS);
        depthStencilState.stencilTestEnable =
            (state == RebindState::STENCIL_TEST_ENABLE ? nonZero : (stencilWrite || state == RebindState::STENCIL_OP));
        depthStencilState.front = stencilOpState;
        depthStencilState.back  = stencilOpState;

        const std::vector<vk::VkRect2D> scissors(1u, vk::makeRect2D(col * half, row * half, half, half));
        vk::GraphicsPipelineWrapper pipeline(ctx.vki, ctx.vkd, ctx.physicalDevice, ctx.device,
                                             context.getDeviceExtensions(), params.pipelineConstructionType);
        pipeline.setDefaultTopology(vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
            .setDefaultMultisampleState()
            .setDefaultColorBlendState()
            .setDynamicState(&dynamicStateInfo)
            .setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, *renderPass, 0u, vertModule,
                                              &rasterizationState)
            .setupFragmentShaderState(pipelineLayout, *renderPass, 0u, fragModule, &depthStencilState)
            .setupFragmentOutputState(*renderPass)
            .setMonolithicPipelineLayout(pipelineLayout)
            .buildPipeline();
        return pipeline;
    };

    const auto setState = [&](vk::VkCommandBuffer cmdBuffer, bool nonZero)
    {
        const auto compareOp = (nonZero ? vk::VK_COMPARE_OP_ALWAYS : vk::VK_COMPARE_OP_NEVER);
        switch (state)
        {
        case RebindState::DEPTH_WRITE_ENABLE:
#ifndef CTS_USES_VULKANSC
            ctx.vkd.cmdSetDepthWriteEnable(cmdBuffer, nonZero);
#else
            ctx.vkd.cmdSetDepthWriteEnableEXT(cmdBuffer, nonZero);
#endif // CTS_USES_VULKANSC
            break;
        case RebindState::STENCIL_WRITE_MASK:
            ctx.vkd.cmdSetStencilWriteMask(cmdBuffer, vk::VK_STENCIL_FACE_FRONT_AND_BACK, (nonZero ? 0xFFu : 0u));
            break;
        case RebindState::DEPTH_TEST_ENABLE:
#ifndef CTS_USES_VULKANSC
            ctx.vkd.cmdSetDepthTestEnable(cmdBuffer, nonZero);
#else
            ctx.vkd.cmdSetDepthTestEnableEXT(cmdBuffer, nonZero);
#endif // CTS_USES_VULKANSC
            break;
        case RebindState::DEPTH_COMPARE_OP:
#ifndef CTS_USES_VULKANSC
            ctx.vkd.cmdSetDepthCompareOp(cmdBuffer, compareOp);
#else
            ctx.vkd.cmdSetDepthCompareOpEXT(cmdBuffer, compareOp);
#endif // CTS_USES_VULKANSC
            break;
        case RebindState::STENCIL_TEST_ENABLE:
#ifndef CTS_USES_VULKANSC
            ctx.vkd.cmdSetStencilTestEnable(cmdBuffer, nonZero);
#else
            ctx.vkd.cmdSetStencilTestEnableEXT(cmdBuffer, nonZero);
#endif // CTS_USES_VULKANSC
            break;
        case RebindState::STENCIL_OP:
#ifndef CTS_USES_VULKANSC
            ctx.vkd.cmdSetStencilOp(cmdBuffer, vk::VK_STENCIL_FACE_FRONT_AND_BACK, vk::VK_STENCIL_OP_KEEP,
                                    vk::VK_STENCIL_OP_REPLACE, vk::VK_STENCIL_OP_KEEP, compareOp);
#else
            ctx.vkd.cmdSetStencilOpEXT(cmdBuffer, vk::VK_STENCIL_FACE_FRONT_AND_BACK, vk::VK_STENCIL_OP_KEEP,
                                       vk::VK_STENCIL_OP_REPLACE, vk::VK_STENCIL_OP_KEEP, compareOp);
#endif // CTS_USES_VULKANSC
            break;
        case RebindState::CULL_MODE:
#ifndef CTS_USES_VULKANSC
            ctx.vkd.cmdSetCullMode(cmdBuffer, (nonZero ? vk::VK_CULL_MODE_FRONT_AND_BACK : vk::VK_CULL_MODE_NONE));
#else
            ctx.vkd.cmdSetCullModeEXT(cmdBuffer, (nonZero ? vk::VK_CULL_MODE_FRONT_AND_BACK : vk::VK_CULL_MODE_NONE));
#endif // CTS_USES_VULKANSC
            break;
        default:
            DE_ASSERT(false);
            break;
        }
    };

    // pipelines[col][row]: the left column has static value 0, the right column a non-zero static value.
    const vk::GraphicsPipelineWrapper pipelines[2][2] = {
        {makePipeline(0, 0), makePipeline(1, 0)},
        {makePipeline(0, 1), makePipeline(1, 1)},
    };

    vk::CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;
    beginCommandBuffer(ctx.vkd, cmdBuffer);
    beginRenderPass(ctx.vkd, cmdBuffer, *renderPass, *framebuffer, vk::makeRect2D(vkExtent), clearColor, clearDepth,
                    clearStencil);
    for (int col = 0; col < 2; ++col)
    {
        pipelines[col][0].bind(cmdBuffer);
        setState(cmdBuffer, col == 0);
        ctx.vkd.cmdDraw(cmdBuffer, 3u, 1u, 0u, 0u);
        pipelines[col][1].bind(cmdBuffer);
        ctx.vkd.cmdDraw(cmdBuffer, 3u, 1u, 0u, 0u); // The state is not set again.
    }
    endRenderPass(ctx.vkd, cmdBuffer);
    {
        const std::vector<vk::VkImageMemoryBarrier> imageBarriers{
            vk::makeImageMemoryBarrier(vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, vk::VK_ACCESS_TRANSFER_READ_BIT,
                                       vk::VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                       vk::VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, colorBuffer.getImage(),
                                       vk::makeImageSubresourceRange(vk::VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u)),
            vk::makeImageMemoryBarrier(vk::VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                                       vk::VK_ACCESS_TRANSFER_READ_BIT,
                                       vk::VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                       vk::VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *dsImage, dsSRR),
        };
        ctx.vkd.cmdPipelineBarrier(cmdBuffer,
                                   (vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                    vk::VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                    vk::VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT),
                                   vk::VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u, nullptr,
                                   de::sizeU32(imageBarriers), de::dataOrNull(imageBarriers));
        const vk::VkImageAspectFlagBits aspects[3] = {vk::VK_IMAGE_ASPECT_COLOR_BIT, vk::VK_IMAGE_ASPECT_DEPTH_BIT,
                                                      vk::VK_IMAGE_ASPECT_STENCIL_BIT};
        const vk::VkImage srcImages[3]             = {colorBuffer.getImage(), *dsImage, *dsImage};
        const vk::VkBuffer dstBuffers[3]           = {colorBuffer.getBuffer(), *depthBuffer, *stencilBuffer};
        for (int i = 0; i < 3; ++i)
        {
            const auto region =
                vk::makeBufferImageCopy(vkExtent, vk::makeImageSubresourceLayers(aspects[i], 0u, 0u, 1u));
            ctx.vkd.cmdCopyImageToBuffer(cmdBuffer, srcImages[i], vk::VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                         dstBuffers[i], 1u, &region);
        }
        const auto transfer2Host = vk::makeMemoryBarrier(vk::VK_ACCESS_TRANSFER_WRITE_BIT, vk::VK_ACCESS_HOST_READ_BIT);
        ctx.vkd.cmdPipelineBarrier(cmdBuffer, vk::VK_PIPELINE_STAGE_TRANSFER_BIT, vk::VK_PIPELINE_STAGE_HOST_BIT, 0u,
                                   1u, &transfer2Host, 0u, nullptr, 0u, nullptr);
    }
    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    // References: each column is uniform.
    tcu::TextureLevel refColor(tcuFormat, fbExtent.x(), fbExtent.y());
    tcu::TextureLevel refDepth(depthFormat, fbExtent.x(), fbExtent.y());
    tcu::TextureLevel refStencil(stencilFmt, fbExtent.x(), fbExtent.y());
    for (int col = 0; col < 2; ++col)
    {
        tcu::clear(tcu::getSubregion(refColor.getAccess(), col * half, 0, half, fbExtent.y()),
                   (drawn[col] ? geomColor : clearColor));
        tcu::clearDepth(tcu::getSubregion(refDepth.getAccess(), col * half, 0, half, fbExtent.y()), expectedDepth[col]);
        tcu::clearStencil(tcu::getSubregion(refStencil.getAccess(), col * half, 0, half, fbExtent.y()),
                          static_cast<int>(expectedStencil[col]));
    }

    auto &log = context.getTestContext().getLog();
    vk::invalidateAlloc(ctx.vkd, ctx.device, colorBuffer.getBufferAllocation());
    vk::invalidateAlloc(ctx.vkd, ctx.device, depthBuffer.getAllocation());
    vk::invalidateAlloc(ctx.vkd, ctx.device, stencilBuffer.getAllocation());
    const tcu::ConstPixelBufferAccess resColor(tcuFormat, fbExtent, colorBuffer.getBufferAllocation().getHostPtr());
    const tcu::ConstPixelBufferAccess resDepth(depthFormat, fbExtent, depthBuffer.getAllocation().getHostPtr());
    const tcu::ConstPixelBufferAccess resStencil(stencilFmt, fbExtent, stencilBuffer.getAllocation().getHostPtr());

    if (!tcu::floatThresholdCompare(log, "ColorResult", "", refColor.getAccess(), resColor, tcu::Vec4(0.0f),
                                    tcu::COMPARE_LOG_ON_ERROR))
        return tcu::TestStatus::fail("Unexpected color; a draw did not use the dynamic state value");
    // The two possible depth values (0.5 and 0.75) are far apart; the threshold only absorbs UNORM rounding.
    if (!tcu::dsThresholdCompare(log, "DepthResult", "", refDepth.getAccess(), resDepth, 0.01f,
                                 tcu::COMPARE_LOG_ON_ERROR))
        return tcu::TestStatus::fail("Unexpected depth; a draw did not use the dynamic state value");
    if (!tcu::dsThresholdCompare(log, "StencilResult", "", refStencil.getAccess(), resStencil, 0.0f,
                                 tcu::COMPARE_LOG_ON_ERROR))
        return tcu::TestStatus::fail("Unexpected stencil; a draw did not use the dynamic state value");

    return tcu::TestStatus::pass("Pass");
}

} // namespace

// General tests for dynamic states
DynamicStateGeneralTests::DynamicStateGeneralTests(tcu::TestContext &testCtx,
                                                   vk::PipelineConstructionType pipelineConstructionType)
    : TestCaseGroup(testCtx, "general_state")
    , m_pipelineConstructionType(pipelineConstructionType)
{
    /* Left blank on purpose */
}

DynamicStateGeneralTests::~DynamicStateGeneralTests(void)
{
}

void DynamicStateGeneralTests::init(void)
{
    ShaderMap basePaths;
    basePaths[glu::SHADERTYPE_FRAGMENT] = "vulkan/dynamic_state/VertexFetch.frag";
    basePaths[glu::SHADERTYPE_MESH]     = nullptr;
    basePaths[glu::SHADERTYPE_VERTEX]   = nullptr;

    for (int i = 0; i < 2; ++i)
    {
        const bool isMesh = (i > 0);
        ShaderMap shaderPaths(basePaths);
        std::string nameSuffix;
        FunctionSupport0::Function checkSupportFunc;

        if (isMesh)
        {
#ifndef CTS_USES_VULKANSC
            shaderPaths[glu::SHADERTYPE_MESH] = "vulkan/dynamic_state/VertexFetch.mesh";
            nameSuffix                        = "_mesh";
            checkSupportFunc                  = checkMeshShaderSupport;
#else
            continue;
#endif // CTS_USES_VULKANSC
        }
        else
        {
            shaderPaths[glu::SHADERTYPE_VERTEX] = "vulkan/dynamic_state/VertexFetch.vert";
            checkSupportFunc                    = checkNothing;
        }

        // Perform multiple draws with different VP states (scissor test)
        addChild(new InstanceFactory<StateSwitchTestInstance, FunctionSupport0>(
            m_testCtx, "state_switch" + nameSuffix, m_pipelineConstructionType, shaderPaths, checkSupportFunc));
        // Check if binding order is not important for pipeline configuration
        addChild(new InstanceFactory<BindOrderTestInstance, FunctionSupport0>(
            m_testCtx, "bind_order" + nameSuffix, m_pipelineConstructionType, shaderPaths, checkSupportFunc));
        if (!isMesh)
        {
            // Check if bound states are persistent across pipelines
            addChild(new InstanceFactory<StatePersistenceTestInstance>(m_testCtx, "state_persistence" + nameSuffix,
                                                                       m_pipelineConstructionType, shaderPaths));
        }
    }

    addFunctionCaseWithPrograms(this, "static_stencil_mask_zero", checkStaticStencilMaskZeroSupport,
                                initStaticStencilMaskZeroPrograms, staticStencilMaskZeroProgramsTest,
                                m_pipelineConstructionType);

    // Shader objects have no VkPipeline or static pipeline state to rebind.
    if (!vk::isConstructionTypeShaderObject(m_pipelineConstructionType))
    {
        addFunctionCaseWithPrograms(this, "double_static_bind", initDoubleBindPrograms, doubleBindTest);

        // Dynamic state must persist when a second pipeline with the same dynamic state is bound without setting it again.
        const struct
        {
            RebindState state;
            const char *name;
        } rebindCases[] = {
            {RebindState::DEPTH_WRITE_ENABLE, "rebind_depth_write_enable"},
            {RebindState::STENCIL_WRITE_MASK, "rebind_stencil_write_mask"},
            {RebindState::DEPTH_TEST_ENABLE, "rebind_depth_test_enable"},
            {RebindState::DEPTH_COMPARE_OP, "rebind_depth_compare_op"},
            {RebindState::STENCIL_TEST_ENABLE, "rebind_stencil_test_enable"},
            {RebindState::STENCIL_OP, "rebind_stencil_op"},
            {RebindState::CULL_MODE, "rebind_cull_mode"},
        };
        for (const auto &rebindCase : rebindCases)
            addFunctionCaseWithPrograms(this, rebindCase.name, checkRebindSupport, initRebindPrograms, rebindTest,
                                        RebindParams{rebindCase.state, m_pipelineConstructionType});
    }
}

} // namespace DynamicState
} // namespace vkt
