/*-------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2018 Google Inc.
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
 * \brief Descriptor set tests
 *//*--------------------------------------------------------------------*/

#include "amber/vktAmberTestCase.hpp"
#include "vktApiDescriptorSetTests.hpp"
#include "vktTestCaseUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkMemUtil.hpp"
#include "vktApiBufferComputeInstance.hpp"
#include "vktApiComputeInstanceResultBuffer.hpp"
#include "vkBarrierUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkObjUtil.hpp"

#include "vkRefUtil.hpp"
#include "vkPrograms.hpp"

namespace vkt::api
{

namespace
{

using namespace std;
using namespace vk;

// Descriptor set layout used to create a pipeline layout is destroyed prior to creating a pipeline
Move<VkPipelineLayout> createPipelineLayoutDestroyDescriptorSetLayout(Context &context)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();
    Unique<VkDescriptorSetLayout> descriptorSetLayout(createDescriptorSetLayout(context));

    const VkPipelineLayoutCreateInfo pipelineLayoutCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, // VkStructureType sType;
        nullptr,                                       // const void* pNext;
        (VkPipelineLayoutCreateFlags)0,                // VkPipelineLayoutCreateFlags flags;
        1u,                                            // uint32_t setLayoutCount;
        &descriptorSetLayout.get(),                    // const VkDescriptorSetLayout* pSetLayouts;
        0u,                                            // uint32_t pushConstantRangeCount;
        nullptr                                        // const VkPushConstantRange* pPushConstantRanges;
    };

    return createPipelineLayout(vk, device, &pipelineLayoutCreateInfo);
}

tcu::TestStatus descriptorSetLayoutLifetimeGraphicsTest(Context &context)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();
    uint32_t queueFamilyIndex = context.getUniversalQueueFamilyIndex();
    const VkQueue queue       = context.getUniversalQueue();

    Unique<VkPipelineLayout> pipelineLayout(createPipelineLayoutDestroyDescriptorSetLayout(context));

    const Unique<VkShaderModule> vertexShaderModule(
        createShaderModule(vk, device, context.getBinaryCollection().get("vertex"), 0));

    const VkPipelineShaderStageCreateInfo shaderStageCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                             // const void* pNext;
        (VkPipelineShaderStageCreateFlags)0,                 // VkPipelineShaderStageCreateFlags flags;
        VK_SHADER_STAGE_VERTEX_BIT,                          // VkShaderStageFlagBits stage;
        vertexShaderModule.get(),                            // VkShaderModule shader;
        "main",                                              // const char* pName;
        nullptr,                                             // const VkSpecializationInfo* pSpecializationInfo;
    };

    const VkPipelineVertexInputStateCreateInfo vertexInputStateCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                   // const void* pNext;
        (VkPipelineVertexInputStateCreateFlags)0,                  // VkPipelineVertexInputStateCreateFlags flags;
        0u,                                                        // uint32_t vertexBindingDescriptionCount;
        nullptr, // const VkVertexInputBindingDescription* pVertexBindingDescriptions;
        0u,      // uint32_t vertexAttributeDescriptionCount;
        nullptr  // const VkVertexInputAttributeDescription* pVertexAttributeDescriptions;
    };

    const VkPipelineInputAssemblyStateCreateInfo inputAssemblyStateCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                     // const void* pNext;
        (VkPipelineInputAssemblyStateCreateFlags)0,                  // VkPipelineInputAssemblyStateCreateFlags flags;
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,                        // VkPrimitiveTopology topology;
        VK_FALSE                                                     // VkBool32 primitiveRestartEnable;
    };

    const VkPipelineRasterizationStateCreateInfo rasterizationStateCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                    // const void* pNext;
        (VkPipelineRasterizationStateCreateFlags)0,                 // VkPipelineRasterizationStateCreateFlags flags;
        VK_FALSE,                                                   // VkBool32 depthClampEnable;
        VK_TRUE,                                                    // VkBool32 rasterizerDiscardEnable;
        VK_POLYGON_MODE_FILL,                                       // VkPolygonMode polygonMode;
        VK_CULL_MODE_NONE,                                          // VkCullModeFlags cullMode;
        VK_FRONT_FACE_CLOCKWISE,                                    // VkFrontFace frontFace;
        VK_FALSE,                                                   // VkBool32 depthBiasEnable;
        0.0f,                                                       // float depthBiasConstantFactor;
        0.0f,                                                       // float depthBiasClamp;
        0.0f,                                                       // float depthBiasSlopeFactor;
        1.0f                                                        // float lineWidth;
    };

    const VkSubpassDescription subpassDescription = {
        (VkSubpassDescriptionFlags)0,    // VkSubpassDescriptionFlags flags;
        VK_PIPELINE_BIND_POINT_GRAPHICS, // VkPipelineBindPoint                pipelineBindPoint
        0u,                              // uint32_t                            inputAttachmentCount
        nullptr,                         // const VkAttachmentReference*        pInputAttachments
        0u,                              // uint32_t                            colorAttachmentCount
        nullptr,                         // const VkAttachmentReference*        pColorAttachments
        nullptr,                         // const VkAttachmentReference*        pResolveAttachments
        nullptr,                         // const VkAttachmentReference*        pDepthStencilAttachment
        0u,                              // uint32_t                            preserveAttachmentCount
        nullptr                          // const uint32_t*                    pPreserveAttachments
    };

    const VkRenderPassCreateInfo renderPassCreateInfo = {
        VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, // VkStructureType sType;
        nullptr,                                   // const void* pNext;
        (VkRenderPassCreateFlags)0,                // VkRenderPassCreateFlags flags;
        0u,                                        // uint32_t                            attachmentCount
        nullptr,                                   // const VkAttachmentDescription*    pAttachments
        1u,                                        // uint32_t                            subpassCount
        &subpassDescription,                       // const VkSubpassDescription*        pSubpasses
        0u,                                        // uint32_t                            dependencyCount
        nullptr                                    // const VkSubpassDependency*        pDependencies
    };

    Unique<VkRenderPass> renderPass(createRenderPass(vk, device, &renderPassCreateInfo));

    const VkGraphicsPipelineCreateInfo graphicsPipelineCreateInfo = {
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                         // const void* pNext;
        (VkPipelineCreateFlags)0,                        // VkPipelineCreateFlags flags;
        1u,                                              // uint32_t stageCount;
        &shaderStageCreateInfo,                          // const VkPipelineShaderStageCreateInfo* pStages;
        &vertexInputStateCreateInfo,   // const VkPipelineVertexInputStateCreateInfo* pVertexInputState;
        &inputAssemblyStateCreateInfo, // const VkPipelineInputAssemblyStateCreateInfo* pInputAssemblyState;
        nullptr,                       // const VkPipelineTessellationStateCreateInfo* pTessellationState;
        nullptr,                       // const VkPipelineViewportStateCreateInfo* pViewportState;
        &rasterizationStateCreateInfo, // const VkPipelineRasterizationStateCreateInfo* pRasterizationState;
        nullptr,                       // const VkPipelineMultisampleStateCreateInfo* pMultisampleState;
        nullptr,                       // const VkPipelineDepthStencilStateCreateInfo* pDepthStencilState;
        nullptr,                       // const VkPipelineColorBlendStateCreateInfo* pColorBlendState;
        nullptr,                       // const VkPipelineDynamicStateCreateInfo* pDynamicState;
        pipelineLayout.get(),          // VkPipelineLayout layout;
        renderPass.get(),              // VkRenderPass renderPass;
        0u,                            // uint32_t subpass;
        VK_NULL_HANDLE,                // VkPipeline basePipelineHandle;
        0                              // int basePipelineIndex;
    };

    Unique<VkPipeline> graphicsPipeline(
        createGraphicsPipeline(vk, device, VK_NULL_HANDLE, &graphicsPipelineCreateInfo));

    VkFramebufferCreateInfo framebufferCreateInfo{
        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, // VkStructureType            sType
        nullptr,                                   // const void*                pNext
        0,                                         // VkFramebufferCreateFlags    flags
        *renderPass,                               // VkRenderPass                renderPass
        0,                                         // uint32_t                    attachmentCount
        nullptr,                                   // const VkImageView*        pAttachments
        16,                                        // uint32_t                    width
        16,                                        // uint32_t                    height
        1                                          // uint32_t                    layers
    };

    Move<VkFramebuffer> framebuffer = createFramebuffer(vk, device, &framebufferCreateInfo);

    const VkCommandPoolCreateInfo cmdPoolInfo = {
        VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, // Stype
        nullptr,                                    // PNext
        0,                                          // flags
        queueFamilyIndex,                           // queuefamilyindex
    };

    const Unique<VkCommandPool> cmdPool(createCommandPool(vk, device, &cmdPoolInfo));

    const VkCommandBufferAllocateInfo cmdBufParams = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, // VkStructureType sType;
        nullptr,                                        // const void* pNext;
        *cmdPool,                                       // VkCommandPool pool;
        VK_COMMAND_BUFFER_LEVEL_PRIMARY,                // VkCommandBufferLevel level;
        1u,                                             // uint32_t bufferCount;
    };

    const Unique<VkCommandBuffer> cmdBuf(allocateCommandBuffer(vk, device, &cmdBufParams));

    const VkRenderPassBeginInfo renderPassBeginInfo = {
        VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, *renderPass, *framebuffer, {{0, 0}, {16, 16}}, 0, nullptr};

    beginCommandBuffer(vk, *cmdBuf, 0u);
    {
        vk.cmdBeginRenderPass(*cmdBuf, &renderPassBeginInfo, VK_SUBPASS_CONTENTS_INLINE);
        vk.cmdBindPipeline(*cmdBuf, VK_PIPELINE_BIND_POINT_GRAPHICS, *graphicsPipeline);
        vk.cmdDraw(*cmdBuf, 3u, 1u, 0, 0);
        vk.cmdEndRenderPass(*cmdBuf);
    }
    endCommandBuffer(vk, *cmdBuf);

    submitCommandsAndWait(vk, device, queue, *cmdBuf);

    // Test should always pass
    return tcu::TestStatus::pass("Pass");
}

tcu::TestStatus descriptorSetLayoutLifetimeComputeTest(Context &context)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();
    uint32_t queueFamilyIndex = context.getUniversalQueueFamilyIndex();
    const VkQueue queue       = context.getUniversalQueue();
    Allocator &allocator      = context.getDefaultAllocator();
    const ComputeInstanceResultBuffer result(vk, device, allocator, 0.0f);

    Unique<VkPipelineLayout> pipelineLayout(createPipelineLayoutDestroyDescriptorSetLayout(context));

    const Unique<VkShaderModule> computeShaderModule(
        createShaderModule(vk, device, context.getBinaryCollection().get("compute"), 0));

    const VkPipelineShaderStageCreateInfo shaderStageCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                             // const void* pNext;
        (VkPipelineShaderStageCreateFlags)0,                 // VkPipelineShaderStageCreateFlags flags;
        VK_SHADER_STAGE_COMPUTE_BIT,                         // VkShaderStageFlagBits stage;
        computeShaderModule.get(),                           // VkShaderModule shader;
        "main",                                              // const char* pName;
        nullptr                                              // const VkSpecializationInfo* pSpecializationInfo;
    };

    const VkComputePipelineCreateInfo computePipelineCreateInfo = {
        VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, // VkStructureType                    sType
        nullptr,                                        // const void*                        pNext
        (VkPipelineCreateFlags)0,                       // VkPipelineCreateFlags            flags
        shaderStageCreateInfo,                          // VkPipelineShaderStageCreateInfo    stage
        pipelineLayout.get(),                           // VkPipelineLayout                    layout
        VK_NULL_HANDLE,                                 // VkPipeline                        basePipelineHandle
        0                                               // int                                basePipelineIndex
    };

    const uint32_t offset          = (0u);
    const uint32_t addressableSize = 256;
    const uint32_t dataSize        = 8;
    de::MovePtr<Allocation> bufferMem;
    const Unique<VkBuffer> buffer(createDataBuffer(context, offset, addressableSize, 0x00, dataSize, 0x5A, &bufferMem));
    const Unique<VkDescriptorSetLayout> descriptorSetLayout(createDescriptorSetLayout(context));
    const Unique<VkDescriptorPool> descriptorPool(createDescriptorPool(context));
    const Unique<VkDescriptorSet> descriptorSet(
        createDescriptorSet(context, *descriptorPool, *descriptorSetLayout, *buffer, offset, result.getBuffer()));

    Unique<VkPipeline> computePipeline(createComputePipeline(vk, device, VK_NULL_HANDLE, &computePipelineCreateInfo));

    const VkCommandPoolCreateInfo cmdPoolInfo = {
        VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, // Stype
        nullptr,                                    // PNext
        0,                                          // flags
        queueFamilyIndex,                           // queuefamilyindex
    };

    const Unique<VkCommandPool> cmdPool(createCommandPool(vk, device, &cmdPoolInfo));

    const VkCommandBufferAllocateInfo cmdBufParams = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, // VkStructureType sType;
        nullptr,                                        // const void* pNext;
        *cmdPool,                                       // VkCommandPool pool;
        VK_COMMAND_BUFFER_LEVEL_PRIMARY,                // VkCommandBufferLevel level;
        1u,                                             // uint32_t bufferCount;
    };

    const Unique<VkCommandBuffer> cmdBuf(allocateCommandBuffer(vk, device, &cmdBufParams));

    beginCommandBuffer(vk, *cmdBuf, 0u);
    {
        vk.cmdBindPipeline(*cmdBuf, VK_PIPELINE_BIND_POINT_COMPUTE, *computePipeline);
        vk.cmdBindDescriptorSets(*cmdBuf, VK_PIPELINE_BIND_POINT_COMPUTE, *pipelineLayout, 0, 1u, &*descriptorSet, 0,
                                 0);
        vk.cmdDispatch(*cmdBuf, 1u, 1u, 1u);
    }
    endCommandBuffer(vk, *cmdBuf);

    submitCommandsAndWait(vk, device, queue, *cmdBuf);

    // Test should always pass
    return tcu::TestStatus::pass("Pass");
}

tcu::TestStatus emptyDescriptorSetLayoutTest(Context &context,
                                             VkDescriptorSetLayoutCreateFlags descriptorSetLayoutCreateFlags)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();

#ifndef CTS_USES_VULKANSC
    if (descriptorSetLayoutCreateFlags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR)
        context.requireDeviceFunctionality("VK_KHR_push_descriptor");
#endif // CTS_USES_VULKANSC

    const VkDescriptorSetLayoutCreateInfo descriptorSetLayoutCreateInfo = {
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, // VkStructureType                        sType;
        nullptr,                                             // const void*                            pNext;
        descriptorSetLayoutCreateFlags,                      // VkDescriptorSetLayoutCreateFlags       flags;
        0u,                                                  // uint32_t                               bindingCount;
        nullptr                                              // const VkDescriptorSetLayoutBinding*    pBindings;
    };

    Unique<VkDescriptorSetLayout> descriptorSetLayout(
        createDescriptorSetLayout(vk, device, &descriptorSetLayoutCreateInfo));

    // Test should always pass
    return tcu::TestStatus::pass("Pass");
}

tcu::TestStatus descriptorSetLayoutBindingOrderingTest(Context &context)
{
    /*
        This test tests that if dstBinding has fewer than
        descriptorCount array elements remaining starting from dstArrayElement,
        then the remainder will be used to update the subsequent binding.
    */

    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();
    uint32_t queueFamilyIndex = context.getUniversalQueueFamilyIndex();
    const VkQueue queue       = context.getUniversalQueue();

    const Unique<VkShaderModule> computeShaderModule(
        createShaderModule(vk, device, context.getBinaryCollection().get("compute"), 0));

    de::MovePtr<BufferWithMemory> buffer;
    buffer              = de::MovePtr<BufferWithMemory>(new BufferWithMemory(
        vk, device, context.getDefaultAllocator(), makeBufferCreateInfo(4u, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT),
        MemoryRequirement::HostVisible));
    uint32_t *bufferPtr = (uint32_t *)buffer->getAllocation().getHostPtr();
    *bufferPtr          = 5;

    de::MovePtr<BufferWithMemory> resultBuffer;
    resultBuffer = de::MovePtr<BufferWithMemory>(new BufferWithMemory(
        vk, device, context.getDefaultAllocator(), makeBufferCreateInfo(4u * 3, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        MemoryRequirement::HostVisible));

    const VkDescriptorBufferInfo descriptorBufferInfos[] = {
        {
            buffer->get(), // VkBuffer            buffer
            0u,            // VkDeviceSize        offset
            VK_WHOLE_SIZE  // VkDeviceSize        range
        },
        {
            buffer->get(), // VkBuffer            buffer
            0u,            // VkDeviceSize        offset
            VK_WHOLE_SIZE  // VkDeviceSize        range
        },
        {
            buffer->get(), // VkBuffer            buffer
            0u,            // VkDeviceSize        offset
            VK_WHOLE_SIZE  // VkDeviceSize        range
        },
    };

    const VkDescriptorBufferInfo descriptorBufferInfoResult = {
        resultBuffer->get(), // VkBuffer            buffer
        0u,                  // VkDeviceSize        offset
        VK_WHOLE_SIZE        // VkDeviceSize        range
    };

    const VkDescriptorSetLayoutBinding layoutBindings[] = {
        {
            0u,                                // uint32_t binding;
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // VkDescriptorType descriptorType;
            2u,                                // uint32_t descriptorCount;
            VK_SHADER_STAGE_ALL,               // VkShaderStageFlags stageFlags;
            nullptr                            // const VkSampler* pImmutableSamplers;
        },
        {
            1u,                                // uint32_t binding;
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // VkDescriptorType descriptorType;
            1u,                                // uint32_t descriptorCount;
            VK_SHADER_STAGE_ALL,               // VkShaderStageFlags stageFlags;
            nullptr                            // const VkSampler* pImmutableSamplers;
        },
        {
            2u,                                // uint32_t binding;
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, // VkDescriptorType descriptorType;
            1u,                                // uint32_t descriptorCount;
            VK_SHADER_STAGE_ALL,               // VkShaderStageFlags stageFlags;
            nullptr                            // const VkSampler* pImmutableSamplers;
        }};

    const VkDescriptorSetLayoutCreateInfo descriptorSetLayoutCreateInfo = {
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, // VkStructureType sType;
        nullptr,                                             // const void* pNext;
        0u,                                                  // VkDescriptorSetLayoutCreateFlags flags;
        DE_LENGTH_OF_ARRAY(layoutBindings),                  // uint32_t bindingCount;
        layoutBindings                                       // const VkDescriptorSetLayoutBinding* pBindings;
    };

    Move<VkDescriptorSetLayout> descriptorSetLayout(
        createDescriptorSetLayout(vk, device, &descriptorSetLayoutCreateInfo));

    const VkDescriptorPoolSize poolSize[] = {
        {
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // VkDescriptorType                type
            3u                                 // uint32_t                        descriptorCount
        },
        {
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, // VkDescriptorType                type
            1u                                 // uint32_t                        descriptorCount
        }};

    const VkDescriptorPoolCreateInfo descriptorPoolCreateInfo = {
        VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, // VkStructureType                sType
        nullptr,                                       // const void*                    pNext
        0u,                                            // VkDescriptorPoolCreateFlags    flags
        1u,                                            // uint32_t                        maxSets
        2u,                                            // uint32_t                        poolSizeCount
        poolSize                                       // const VkDescriptorPoolSize*    pPoolSizes
    };

    Move<VkDescriptorPool> descriptorPool(createDescriptorPool(vk, device, &descriptorPoolCreateInfo));

    VkDescriptorSet descriptorSet;
    {
        const VkDescriptorSetAllocateInfo allocInfo = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, // VkStructure                        sType
            nullptr,                                        // const void*                        pNext
            *descriptorPool,                                // VkDescriptorPool                    descriptorPool
            1u,                                             // uint32_t                            descriptorSetCount
            &*descriptorSetLayout                           // const VkDescriptorSetLayout*        pSetLayouts
        };

        VK_CHECK(vk.allocateDescriptorSets(device, &allocInfo, &descriptorSet));
    }

    const VkWriteDescriptorSet descriptorWrite = {
        VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, // VkStructureType                    sType
        nullptr,                                // const void*                        pNext
        descriptorSet,                          // VkDescriptorSet                    dstSet
        0u,                                     // uint32_t                            dstBinding
        0u,                                     // uint32_t                            dstArrayElement
        3u,                                     // uint32_t                            descriptorCount
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,      // VkDescriptorType                    descriptorType
        nullptr,                                // const VkDescriptorImageInfo        pImageInfo
        descriptorBufferInfos,                  // const VkDescriptorBufferInfo*    pBufferInfo
        nullptr                                 // const VkBufferView*                pTexelBufferView
    };

    const VkWriteDescriptorSet descriptorWriteResult = {
        VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, // VkStructureType                    sType
        nullptr,                                // const void*                        pNext
        descriptorSet,                          // VkDescriptorSet                    dstSet
        2u,                                     // uint32_t                            dstBinding
        0u,                                     // uint32_t                            dstArrayElement
        1u,                                     // uint32_t                            descriptorCount
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,      // VkDescriptorType                    descriptorType
        nullptr,                                // const VkDescriptorImageInfo        pImageInfo
        &descriptorBufferInfoResult,            // const VkDescriptorBufferInfo*    pBufferInfo
        nullptr                                 // const VkBufferView*                pTexelBufferView
    };

    const VkCommandPoolCreateInfo cmdPoolInfo = {
        VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, // VkStructureType                    Stype
        nullptr,                                    // const void*                        PNext
        0,                                          // VkCommandPoolCreateFlags            flags
        queueFamilyIndex,                           // uint32_t                            queuefamilyindex
    };

    const Unique<VkCommandPool> cmdPool(createCommandPool(vk, device, &cmdPoolInfo));

    const VkCommandBufferAllocateInfo cmdBufParams = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, // VkStructureType sType;
        nullptr,                                        // const void* pNext;
        *cmdPool,                                       // VkCommandPool pool;
        VK_COMMAND_BUFFER_LEVEL_PRIMARY,                // VkCommandBufferLevel level;
        1u,                                             // uint32_t bufferCount;
    };

    const Unique<VkCommandBuffer> cmdBuf(allocateCommandBuffer(vk, device, &cmdBufParams));

    const VkPipelineLayoutCreateInfo pipelineLayoutCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, // VkStructureType                    sType
        nullptr,                                       // const void*                        pNext
        0,                                             // VkPipelineLayoutCreateFlags        flags
        1u,                                            // uint32_t                            setLayoutCount
        &*descriptorSetLayout,                         // const VkDescriptorSetLayout*        pSetLayouts
        0u,                                            // uint32_t                            pushConstantRangeCount
        nullptr                                        // const VkPushConstantRange*        pPushConstantRanges
    };

    Move<VkPipelineLayout> pipelineLayout(createPipelineLayout(vk, device, &pipelineLayoutCreateInfo));

    const VkPipelineShaderStageCreateInfo shaderStageCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                             // const void* pNext;
        (VkPipelineShaderStageCreateFlags)0,                 // VkPipelineShaderStageCreateFlags flags;
        VK_SHADER_STAGE_COMPUTE_BIT,                         // VkShaderStageFlagBits stage;
        computeShaderModule.get(),                           // VkShaderModule shader;
        "main",                                              // const char* pName;
        nullptr                                              // const VkSpecializationInfo* pSpecializationInfo;
    };

    const VkComputePipelineCreateInfo computePipelineCreateInfo = {
        VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, // VkStructureType                    sType
        nullptr,                                        // const void*                        pNext
        (VkPipelineCreateFlags)0,                       // VkPipelineCreateFlags            flags
        shaderStageCreateInfo,                          // VkPipelineShaderStageCreateInfo    stage
        *pipelineLayout,                                // VkPipelineLayout                    layout
        VK_NULL_HANDLE,                                 // VkPipeline                        basePipelineHandle
        0                                               // int                                basePipelineIndex
    };

    Unique<VkPipeline> computePipeline(createComputePipeline(vk, device, VK_NULL_HANDLE, &computePipelineCreateInfo));

    beginCommandBuffer(vk, *cmdBuf, 0u);
    {
        vk.cmdBindPipeline(*cmdBuf, VK_PIPELINE_BIND_POINT_COMPUTE, *computePipeline);
        vk.updateDescriptorSets(device, 1u, &descriptorWrite, 0u, nullptr);
        vk.updateDescriptorSets(device, 1u, &descriptorWriteResult, 0u, nullptr);
        vk.cmdBindDescriptorSets(*cmdBuf, VK_PIPELINE_BIND_POINT_COMPUTE, *pipelineLayout, 0, 1u, &descriptorSet, 0,
                                 nullptr);
        flushAlloc(vk, device, buffer->getAllocation());
        vk.cmdDispatch(*cmdBuf, 1u, 1u, 1u);
    }

    endCommandBuffer(vk, *cmdBuf);
    submitCommandsAndWait(vk, device, queue, *cmdBuf);

    const Allocation &bufferAllocationResult = resultBuffer->getAllocation();
    invalidateAlloc(vk, device, bufferAllocationResult);

    const uint32_t *resultPtr = static_cast<uint32_t *>(bufferAllocationResult.getHostPtr());

    if (resultPtr[0] == 5 && resultPtr[1] == 5 && resultPtr[2] == 5)
        return tcu::TestStatus::pass("Pass");
    else
        return tcu::TestStatus::fail("Fail");
}

enum class ZeroDescriptorsTestMode
{
    ONE_SET_ZERO_BINDINGS = 0,
    TWO_SETS_FIRST_WITH_ZERO_BINDINGS,
};

class ZeroDescriptorsTestInstance : public TestInstance
{
public:
    ZeroDescriptorsTestInstance(Context &context, ZeroDescriptorsTestMode mode) : TestInstance(context), m_mode(mode)
    {
    }
    virtual ~ZeroDescriptorsTestInstance(void) = default;

    tcu::TestStatus iterate(void);

private:
    const ZeroDescriptorsTestMode m_mode;
};

tcu::TestStatus ZeroDescriptorsTestInstance::iterate(void)
{
    const auto ctx                  = m_context.getContextCommonData();
    const VkExtent3D extent         = {16, 16, 1};
    const VkFormat format           = VK_FORMAT_R8G8B8A8_UNORM;
    const VkImageUsageFlags fbUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    const bool useTwoSets           = (m_mode == ZeroDescriptorsTestMode::TWO_SETS_FIRST_WITH_ZERO_BINDINGS);

    ImageWithBuffer colorBuffer(ctx.vkd, ctx.device, ctx.allocator, extent, format, fbUsage, VK_IMAGE_TYPE_2D);

    Move<VkSampler> sampler;
    Move<VkImageView> textureView;
    de::SharedPtr<ImageWithMemory> textureImage;

    if (useTwoSets)
    {
        // when we have two sets, the second set has a single combined image sampler descriptor
        VkImageCreateInfo ici = initVulkanStructure();
        ici.imageType         = VK_IMAGE_TYPE_2D;
        ici.format            = format;
        ici.extent            = extent;
        ici.mipLevels         = 1;
        ici.arrayLayers       = 1;
        ici.samples           = VK_SAMPLE_COUNT_1_BIT;
        ici.usage             = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

        using SPIWM    = de::SharedPtr<ImageWithMemory>;
        textureImage   = SPIWM(new ImageWithMemory(ctx.vkd, ctx.device, ctx.allocator, ici, MemoryRequirement::Any));
        const auto ssr = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
        textureView    = makeImageView(ctx.vkd, ctx.device, **textureImage, VK_IMAGE_VIEW_TYPE_2D, format, ssr);

        VkSamplerCreateInfo sci = initVulkanStructure();
        sci.maxAnisotropy       = 1.0f;
        sampler                 = createSampler(ctx.vkd, ctx.device, &sci);
    }

    const auto colorView   = colorBuffer.getImageView();
    const auto renderPass  = makeRenderPass(ctx.vkd, ctx.device, format);
    const auto framebuffer = makeFramebuffer(ctx.vkd, ctx.device, *renderPass, colorView, extent.width, extent.height);

    const auto vertexModule(createShaderModule(ctx.vkd, ctx.device, m_context.getBinaryCollection().get("vert")));
    const auto fragmentModule(createShaderModule(ctx.vkd, ctx.device, m_context.getBinaryCollection().get("frag")));

    Move<VkDescriptorSetLayout> descriptorSetLayouts[2];
    Move<VkDescriptorPool> descriptorPool;
    Move<VkDescriptorSet> descriptorSets[2];

    // create a descriptor set layout with 0 descriptors
    VkDescriptorSetLayoutCreateInfo dsLayoutCreateInfo = initVulkanStructure();
    descriptorSetLayouts[0] = createDescriptorSetLayout(ctx.vkd, ctx.device, &dsLayoutCreateInfo);
    std::vector<VkDescriptorSetLayout> descriptorSetLayoutHandles{*descriptorSetLayouts[0]};

    // create a descriptor pool with 0 or 1 descriptor depending on test mode
    const VkDescriptorPoolSize dsPoolSize       = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
    VkDescriptorPoolCreateInfo dsPoolCreateInfo = initVulkanStructure();
    dsPoolCreateInfo.flags                      = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dsPoolCreateInfo.maxSets                    = 1u + useTwoSets;
    dsPoolCreateInfo.poolSizeCount              = useTwoSets; // this is tested
    dsPoolCreateInfo.pPoolSizes                 = useTwoSets ? &dsPoolSize : nullptr;
    descriptorPool                              = createDescriptorPool(ctx.vkd, ctx.device, &dsPoolCreateInfo);

    VkDescriptorSetAllocateInfo descriptorSetParams = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr,
                                                       *descriptorPool, 1u, &*descriptorSetLayouts[0]};
    descriptorSets[0]                               = allocateDescriptorSet(ctx.vkd, ctx.device, &descriptorSetParams);
    std::vector<VkDescriptorSet> descriptorSetHandles{*descriptorSets[0]};

    // create a second descriptor set layout with one binding
    if (useTwoSets)
    {
        VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                             VK_SHADER_STAGE_FRAGMENT_BIT, &*sampler};

        dsLayoutCreateInfo.bindingCount = 1u;
        dsLayoutCreateInfo.pBindings    = &binding;

        descriptorSetLayouts[1] = createDescriptorSetLayout(ctx.vkd, ctx.device, &dsLayoutCreateInfo);
        descriptorSetLayoutHandles.push_back(*descriptorSetLayouts[1]);

        descriptorSetParams.pSetLayouts = &*descriptorSetLayouts[1];
        descriptorSets[1]               = allocateDescriptorSet(ctx.vkd, ctx.device, &descriptorSetParams);
        descriptorSetHandles.push_back(*descriptorSets[1]);

        VkDescriptorImageInfo imageInfo =
            makeDescriptorImageInfo(*sampler, *textureView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        DescriptorSetUpdateBuilder()
            .writeSingle(*descriptorSets[1], DescriptorSetUpdateBuilder::Location::binding(0u),
                         VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &imageInfo)
            .update(ctx.vkd, ctx.device);

        clearColorImage(ctx.vkd, ctx.device, ctx.queue, ctx.qfIndex, **textureImage, tcu::Vec4(0.0f, 1.0f, 0.0f, 1.0f),
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    }

    const auto pipelineLayout(makePipelineLayout(ctx.vkd, ctx.device, descriptorSetLayoutHandles));

    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();
    const std::vector<VkViewport> viewports{makeViewport(extent.width, extent.height)};
    const std::vector<VkRect2D> scissors{makeRect2D(extent.width, extent.height)};

    const auto nh               = VK_NULL_HANDLE;
    const auto graphicsPipeline = makeGraphicsPipeline(ctx.vkd, ctx.device, *pipelineLayout, *vertexModule, nh, nh, nh,
                                                       *fragmentModule, *renderPass, viewports, scissors,
                                                       VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0u, 0u, &vertexInputState);

    CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    beginCommandBuffer(ctx.vkd, cmdBuffer);

    // draw full screen triangle
    beginRenderPass(ctx.vkd, cmdBuffer, *renderPass, *framebuffer, scissors[0], tcu::Vec4(0.0f));
    ctx.vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *graphicsPipeline);
    ctx.vkd.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipelineLayout, 0u, 1u + useTwoSets,
                                  descriptorSetHandles.data(), 0u, nullptr);
    ctx.vkd.cmdDraw(cmdBuffer, 3u, 1u, 0u, 0u);
    endRenderPass(ctx.vkd, cmdBuffer);

    tcu::IVec2 size(extent.width, extent.height);
    copyImageToBuffer(ctx.vkd, cmdBuffer, colorBuffer.getImage(), colorBuffer.getBuffer(), size);

    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    auto &resultAlloc = colorBuffer.getBufferAllocation();
    invalidateAlloc(ctx.vkd, ctx.device, resultAlloc);
    uint8_t *resultPtr = static_cast<uint8_t *>(resultAlloc.getHostPtr());

    // verify single color in the center of the image
    uint8_t *middlePtr = resultPtr + (extent.width / 2 + (extent.height / 2) * extent.width) * 4;
    if ((middlePtr[0] == 0) && (middlePtr[1] == 255) && (middlePtr[2] == 0) && (middlePtr[3] == 255))
        return tcu::TestStatus::pass("Pass");

    // log image
    tcu::PixelBufferAccess resultAccess(mapVkFormat(format), extent.width, extent.height, 1, resultPtr);
    m_context.getTestContext().getLog() << tcu::TestLog::Image("Result", "", resultAccess);

    return tcu::TestStatus::fail("Fail");
}

} // namespace

class ZeroDescriptorsTestCase : public TestCase
{
public:
    ZeroDescriptorsTestCase(tcu::TestContext &context, const char *name, ZeroDescriptorsTestMode mode)
        : vkt::TestCase(context, name)
        , m_mode(mode)
    {
    }
    virtual ~ZeroDescriptorsTestCase(void) = default;

    void initPrograms(vk::SourceCollections &sourceCollections) const;
    TestInstance *createInstance(Context &context) const;

private:
    const ZeroDescriptorsTestMode m_mode;
};

void ZeroDescriptorsTestCase::initPrograms(vk::SourceCollections &sourceCollections) const
{
    // generate vertex for full screen triangle
    sourceCollections.glslSources.add("vert") << glu::VertexSource(R"(#version 450
        void main(void)
        {
            const float xCoord = float((gl_VertexIndex     ) & 1);
            const float yCoord = float((gl_VertexIndex >> 1) & 1);
            gl_Position = vec4(vec2(xCoord, yCoord) * 2.0, 0.0f, 1.0f);
        })");

    if (m_mode == ZeroDescriptorsTestMode::ONE_SET_ZERO_BINDINGS)
    {
        sourceCollections.glslSources.add("frag") << glu::FragmentSource(R"(#version 450
            layout(location = 0) out vec4 fragColor;
            void main(void)
            {
                fragColor = vec4(0.0, 1.0, 0.0, 1.0);
            })");
    }
    else if (m_mode == ZeroDescriptorsTestMode::TWO_SETS_FIRST_WITH_ZERO_BINDINGS)
    {
        sourceCollections.glslSources.add("frag") << glu::FragmentSource(R"(#version 450
            layout(set = 1, binding = 0) uniform sampler2D u_sampler;
            layout(location = 0) out vec4 fragColor;
            void main(void)
            {
                fragColor = texture(u_sampler, vec2(0.5));
            })");
    }
}

TestInstance *ZeroDescriptorsTestCase::createInstance(Context &context) const
{
    return new ZeroDescriptorsTestInstance(context, m_mode);
}

void createDescriptorSetLayoutLifetimeGraphicsSource(SourceCollections &dst)
{
    dst.glslSources.add("vertex") << glu::VertexSource("#version 310 es\n"
                                                       "void main (void)\n"
                                                       "{\n"
                                                       "    gl_Position = vec4(0.0, 0.0, 0.0, 1.0);\n"
                                                       "}\n");
}

void createDescriptorSetLayoutLifetimeComputeSource(SourceCollections &dst)
{
    dst.glslSources.add("compute") << glu::ComputeSource(
        "#version 310 es\n"
        "layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;\n"
        "void main (void)\n"
        "{\n"
        "}\n");
}

void createDescriptorSetLayoutBindingOrderingSource(SourceCollections &dst)
{
    dst.glslSources.add("compute") << glu::ComputeSource(
        "#version 310 es\n"
        "layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;\n"
        "layout (set = 0, binding = 0) uniform UniformBuffer0 {\n"
        "    int data;\n"
        "} uniformbufferarray[2];\n"
        "layout (set = 0, binding = 1) uniform UniformBuffer2 {\n"
        "    int data;\n"
        "} uniformbuffer2;\n"
        "layout (set = 0, binding = 2) buffer StorageBuffer {\n"
        "    int result0;\n"
        "    int result1;\n"
        "    int result2;\n"
        "} results;\n"
        "\n"
        "void main (void)\n"
        "{\n"
        "    results.result0 = uniformbufferarray[0].data;\n"
        "    results.result1 = uniformbufferarray[1].data;\n"
        "    results.result2 = uniformbuffer2.data;\n"
        "}\n");
}

tcu::TestCaseGroup *createDescriptorSetLayoutLifetimeTests(tcu::TestContext &testCtx)
{
    // Descriptor set layout lifetime tests
    de::MovePtr<tcu::TestCaseGroup> descriptorSetLayoutLifetimeTests(
        new tcu::TestCaseGroup(testCtx, "descriptor_set_layout_lifetime"));

    // Test descriptor set layout lifetime in graphics pipeline
    addFunctionCaseWithPrograms(descriptorSetLayoutLifetimeTests.get(), "graphics",
                                createDescriptorSetLayoutLifetimeGraphicsSource,
                                descriptorSetLayoutLifetimeGraphicsTest);
    // Test descriptor set layout lifetime in compute pipeline
    addFunctionCaseWithPrograms(descriptorSetLayoutLifetimeTests.get(), "compute",
                                createDescriptorSetLayoutLifetimeComputeSource, descriptorSetLayoutLifetimeComputeTest);

    return descriptorSetLayoutLifetimeTests.release();
}

tcu::TestCaseGroup *createEmptyDescriptorSetLayoutTests(tcu::TestContext &testCtx)
{
    // Create empty descriptor set layout tests
    de::MovePtr<tcu::TestCaseGroup> emptyDescriptorSetLayoutTests(new tcu::TestCaseGroup(testCtx, "empty_set"));

    // Create empty desciptor set layout
    addFunctionCase(emptyDescriptorSetLayoutTests.get(), "normal", emptyDescriptorSetLayoutTest,
                    (VkDescriptorSetLayoutCreateFlags)0u);
#ifndef CTS_USES_VULKANSC
    // Removed from Vulkan SC test set: VK_KHR_push_descriptor extension removed from Vulkan SC
    // Create empty push descriptor set layout
    addFunctionCase(emptyDescriptorSetLayoutTests.get(), "push_descriptor", emptyDescriptorSetLayoutTest,
                    (VkDescriptorSetLayoutCreateFlags)VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR);
#endif // CTS_USES_VULKANSC
    return emptyDescriptorSetLayoutTests.release();
}

tcu::TestCaseGroup *createDescriptorSetLayoutBindingOrderingTests(tcu::TestContext &testCtx)
{
    de::MovePtr<tcu::TestCaseGroup> descriptorSetLayoutBindingOrderingTests(
        new tcu::TestCaseGroup(testCtx, "descriptor_set_layout_binding"));
    // Test subsequent binding update with remaining elements
    addFunctionCaseWithPrograms(descriptorSetLayoutBindingOrderingTests.get(), "update_subsequent_binding",
                                createDescriptorSetLayoutBindingOrderingSource, descriptorSetLayoutBindingOrderingTest);

#ifndef CTS_USES_VULKANSC
    static const char dataDir[] = "api/descriptor_set/descriptor_set_layout_binding";
    descriptorSetLayoutBindingOrderingTests->addChild(
        cts_amber::createAmberTestCase(testCtx, "layout_binding_order", "Test descriptor set layout binding order",
                                       dataDir, "layout_binding_order.amber"));
#endif // CTS_USES_VULKANSC

    return descriptorSetLayoutBindingOrderingTests.release();
}

tcu::TestCaseGroup *createDescriptorSetLayoutTests(tcu::TestContext &testCtx)
{
    de::MovePtr<tcu::TestCaseGroup> descriptorSetLayoutTests(new tcu::TestCaseGroup(testCtx, "descriptor_set_layout"));

    descriptorSetLayoutTests->addChild(createEmptyDescriptorSetLayoutTests(testCtx));

    return descriptorSetLayoutTests.release();
}

tcu::TestCaseGroup *createDescriptorSetZeroDescriptorsTests(tcu::TestContext &testCtx)
{
    de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "zero_descriptors"));

    std::pair<const char *, ZeroDescriptorsTestMode> cases[]{
        {"one_set_zero_bindings", ZeroDescriptorsTestMode::ONE_SET_ZERO_BINDINGS},
        {"two_sets_first_with_zero_bindings", ZeroDescriptorsTestMode::TWO_SETS_FIRST_WITH_ZERO_BINDINGS},
    };

    for (const auto &[name, mode] : cases)
        group->addChild(new ZeroDescriptorsTestCase(testCtx, name, mode));

    return group.release();
}

tcu::TestCaseGroup *createDescriptorSetTests(tcu::TestContext &testCtx)
{
    de::MovePtr<tcu::TestCaseGroup> descriptorSetTests(new tcu::TestCaseGroup(testCtx, "descriptor_set"));

    descriptorSetTests->addChild(createDescriptorSetLayoutLifetimeTests(testCtx));
    descriptorSetTests->addChild(createDescriptorSetLayoutTests(testCtx));
    descriptorSetTests->addChild(createDescriptorSetLayoutBindingOrderingTests(testCtx));
    descriptorSetTests->addChild(createDescriptorSetZeroDescriptorsTests(testCtx));

    return descriptorSetTests.release();
}

} // namespace vkt::api
