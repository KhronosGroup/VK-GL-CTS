/*-------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2026 LunarG, Inc.
 * Copyright (c) 2026 Google LLC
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
 * \brief Tests that drivers do not preload descriptors that are never accessed
 *//*--------------------------------------------------------------------*/

#include "vktBindingDescriptorHeapPreloadTests.hpp"

#include "vktTestCase.hpp"
#include "vkBarrierUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkCmdUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkImageWithMemory.hpp"
#include "vkMemUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkRefUtil.hpp"
#include "vkTypeUtil.hpp"
#include "tcuTestLog.hpp"
#include "tcuVector.hpp"
#include "deSTLUtil.hpp"
#include "deUniquePtr.hpp"

#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

namespace vkt
{
namespace BindingModel
{
namespace
{

using namespace vk;

enum class TestType
{
    PUSH_DATA_BRANCH = 0,
    UBO_BRANCH,
    ZERO_TRIP_LOOP,
    EARLY_RETURN,
    INVOCATION_ID_GUARD,
    CONDITIONAL_FUNCTION_CALL,
    NEVER_TRUE_GUARD,
    DISPATCH_ZERO,
    DISPATCH_ZERO_X,
    DISPATCH_INDIRECT_ZERO,
    DISPATCH_BASE_ZERO,
    DECLARED_BLOCK_TOO_LARGE,
    FAR_CONSTANT_OFFSET,
    FAR_DYNAMIC_INDEX,
};

struct TestParams
{
    TestType testType;
    bool readonlySsbo;
};

enum class ResourceType
{
    UBO = 0,
    TEXTURE,
};

enum class GraphicsTestType
{
    DEPTH_TEST_FAIL = 0,
    STENCIL_TEST_FAIL,
    SCISSOR_ZERO_EXTENT,
    SCISSOR_OUTSIDE_ATTACHMENT,
    SAMPLE_MASK_ZERO,
    CULL_FRONT_AND_BACK,
    DEGENERATE_TRIANGLE,
    OUTSIDE_CLIP_VOLUME,
    RASTERIZER_DISCARD,
    DRAW_ZERO_VERTICES,
    DRAW_ZERO_INSTANCES,
    DRAW_INDIRECT_ZERO,
    DRAW_INDIRECT_COUNT_ZERO,
    DRAW_INDEXED_INDIRECT_ZERO,
    TERMINATE_INVOCATION,
    TASK_EMITS_NO_MESH_TASKS,
    GEOMETRY_EMITS_NO_PRIMITIVES,
};

struct GraphicsTestParams
{
    GraphicsTestType testType;
    ResourceType resourceType;
};

enum class MappingType
{
    INDIRECT_ADDRESS = 0,
    HEAP_WITH_PUSH_INDEX,
    HEAP_WITH_INDIRECT_INDEX,
    HEAP_WITH_INDIRECT_INDEX_ARRAY,
    RESOURCE_HEAP_DATA,
    HEAP_UBO,
    HEAP_SSBO,
    HEAP_TEXTURE,
    HEAP_SAMPLER,
    HEAP_STORAGE_IMAGE,
};

enum class GarbageType
{
    PUSH_DATA = 0,
    INDIRECT_DATA,
    DESCRIPTOR,
};

struct MappingTestParams
{
    MappingType mappingType;
    GarbageType garbageType;
    bool graphics;

    bool isIndirect() const
    {
        return mappingType == MappingType::INDIRECT_ADDRESS || mappingType == MappingType::HEAP_WITH_INDIRECT_INDEX ||
               mappingType == MappingType::HEAP_WITH_INDIRECT_INDEX_ARRAY;
    }

    bool isDirectHeapAccess() const
    {
        return mappingType == MappingType::HEAP_UBO || mappingType == MappingType::HEAP_SSBO ||
               mappingType == MappingType::HEAP_TEXTURE || mappingType == MappingType::HEAP_SAMPLER ||
               mappingType == MappingType::HEAP_STORAGE_IMAGE;
    }

    bool isTexture() const
    {
        return mappingType == MappingType::HEAP_TEXTURE || mappingType == MappingType::HEAP_SAMPLER;
    }
};

struct PushData
{
    VkDeviceAddress resultAddress;
    VkDeviceAddress unifAddress;
    uint32_t cond;
    uint32_t count;
    uint32_t index;
    float z;
    float w;
};

VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize alignment)
{
    DE_ASSERT(deIsPowerOfTwo64(alignment));
    return (value + alignment - 1) & ~(alignment - 1);
}

bool isEmptyDispatch(TestType testType)
{
    return testType == TestType::DISPATCH_ZERO || testType == TestType::DISPATCH_ZERO_X ||
           testType == TestType::DISPATCH_INDIRECT_ZERO || testType == TestType::DISPATCH_BASE_ZERO;
}

bool isOutOfBounds(TestType testType)
{
    return testType == TestType::DECLARED_BLOCK_TOO_LARGE || testType == TestType::FAR_CONSTANT_OFFSET ||
           testType == TestType::FAR_DYNAMIC_INDEX;
}

bool isZeroCountDraw(GraphicsTestType testType)
{
    return testType == GraphicsTestType::DRAW_ZERO_VERTICES || testType == GraphicsTestType::DRAW_ZERO_INSTANCES ||
           testType == GraphicsTestType::DRAW_INDIRECT_ZERO || testType == GraphicsTestType::DRAW_INDIRECT_COUNT_ZERO ||
           testType == GraphicsTestType::DRAW_INDEXED_INDIRECT_ZERO;
}

class PreloadTestInstance : public vkt::TestInstance
{
public:
    PreloadTestInstance(Context &context, const TestParams &params) : vkt::TestInstance(context), m_params(params)
    {
    }
    virtual ~PreloadTestInstance() = default;

    tcu::TestStatus iterate() override;

private:
    const TestParams m_params;
};

tcu::TestStatus PreloadTestInstance::iterate()
{
    const auto &vkd       = m_context.getDeviceInterface();
    const auto device     = m_context.getDevice();
    auto &allocator       = m_context.getDefaultAllocator();
    const auto queue      = m_context.getUniversalQueue();
    const auto queueIndex = m_context.getUniversalQueueFamilyIndex();
    tcu::TestLog &log     = m_context.getTestContext().getLog();

    const uint32_t invocationCount = 64u;
    const uint32_t defaultValue    = 0xAu;
    const uint32_t goodValue       = 0x600DF00Du;

    const VkDeviceSize resultSize = invocationCount * sizeof(uint32_t);
    const VkDeviceSize unifSize   = 16u * sizeof(tcu::UVec4);

    BufferWithMemory resultBuffer(vkd, device, allocator,
                                  makeBufferCreateInfo(2u * resultSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
                                  MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    std::memset(resultBuffer.getAllocation().getHostPtr(), 0, static_cast<size_t>(2u * resultSize));
    flushAlloc(vkd, device, resultBuffer.getAllocation());

    BufferWithMemory unifBuffer(vkd, device, allocator,
                                makeBufferCreateInfo(unifSize, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                                                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                   VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
                                MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    uint32_t *unifData = static_cast<uint32_t *>(unifBuffer.getAllocation().getHostPtr());
    std::memset(unifData, 0, static_cast<size_t>(unifSize));
    unifData[0] = goodValue;
    flushAlloc(vkd, device, unifBuffer.getAllocation());

    const VkDeviceAddress resultAddress = getBufferDeviceAddress(vkd, device, *resultBuffer);
    const VkDeviceAddress unifAddress   = getBufferDeviceAddress(vkd, device, *unifBuffer);

    PushData garbagePushData;
    std::memset(&garbagePushData, 0xff, sizeof(garbagePushData));
    garbagePushData.resultAddress = resultAddress;

    PushData validPushData;
    std::memset(&validPushData, 0, sizeof(validPushData));
    validPushData.resultAddress = resultAddress + resultSize;
    validPushData.unifAddress   = unifAddress;

    if (m_params.testType == TestType::PUSH_DATA_BRANCH || m_params.testType == TestType::EARLY_RETURN ||
        m_params.testType == TestType::CONDITIONAL_FUNCTION_CALL)
    {
        garbagePushData.cond = 0u;
        validPushData.cond   = 1u;
    }
    else if (m_params.testType == TestType::ZERO_TRIP_LOOP)
    {
        garbagePushData.count = 0u;
        validPushData.count   = 1u;
    }
    else if (m_params.testType == TestType::INVOCATION_ID_GUARD)
    {
        garbagePushData.count = 0u;
        validPushData.count   = invocationCount;
    }

    VkDescriptorSetAndBindingMappingEXT mappings[2];
    mappings[0]                              = initVulkanStructure();
    mappings[0].descriptorSet                = 0u;
    mappings[0].firstBinding                 = 0u;
    mappings[0].bindingCount                 = 1u;
    mappings[0].resourceMask                 = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    mappings[0].source                       = VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT;
    mappings[0].sourceData.pushAddressOffset = 0u;
    mappings[1]                              = initVulkanStructure();
    mappings[1].descriptorSet                = 0u;
    mappings[1].firstBinding                 = 1u;
    mappings[1].bindingCount                 = 1u;
    mappings[1].resourceMask                 = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    mappings[1].source                       = VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT;
    mappings[1].sourceData.pushAddressOffset = static_cast<uint32_t>(sizeof(VkDeviceAddress));

    VkShaderDescriptorSetAndBindingMappingInfoEXT mappingInfo = initVulkanStructure();
    mappingInfo.mappingCount                                  = 2u;
    mappingInfo.pMappings                                     = mappings;

    VkPipelineCreateFlags2CreateInfoKHR pipelineFlags = initVulkanStructure();
    pipelineFlags.flags                               = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT;

    const auto shaderModule = createShaderModule(vkd, device, m_context.getBinaryCollection().get("comp"));

    VkComputePipelineCreateInfo pipelineCreateInfo = initVulkanStructure(&pipelineFlags);
    pipelineCreateInfo.stage                       = initVulkanStructure(&mappingInfo);
    pipelineCreateInfo.stage.stage                 = VK_SHADER_STAGE_COMPUTE_BIT;
    pipelineCreateInfo.stage.module                = *shaderModule;
    pipelineCreateInfo.stage.pName                 = "main";
    const auto pipeline = createComputePipeline(vkd, device, VK_NULL_HANDLE, &pipelineCreateInfo);

    VkPushDataInfoEXT garbagePushDataInfo = initVulkanStructure();
    garbagePushDataInfo.offset            = 0u;
    garbagePushDataInfo.data.address      = &garbagePushData;
    garbagePushDataInfo.data.size         = sizeof(garbagePushData);

    VkPushDataInfoEXT validPushDataInfo = initVulkanStructure();
    validPushDataInfo.offset            = 0u;
    validPushDataInfo.data.address      = &validPushData;
    validPushDataInfo.data.size         = sizeof(validPushData);

    const auto cmdPool   = makeCommandPool(vkd, device, queueIndex);
    const auto cmdBuffer = allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vkd, *cmdBuffer);
    vkd.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
    vkd.cmdPushDataEXT(*cmdBuffer, &garbagePushDataInfo);
    vkd.cmdDispatch(*cmdBuffer, 1u, 1u, 1u);
    vkd.cmdPushDataEXT(*cmdBuffer, &validPushDataInfo);
    vkd.cmdDispatch(*cmdBuffer, 1u, 1u, 1u);
    const auto barrier = makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
    cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             &barrier);
    endCommandBuffer(vkd, *cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, *cmdBuffer);

    invalidateAlloc(vkd, device, resultBuffer.getAllocation());

    const uint32_t *results = static_cast<const uint32_t *>(resultBuffer.getAllocation().getHostPtr());

    bool fail = false;
    for (uint32_t i = 0; i < invocationCount; ++i)
    {
        const uint32_t validValue =
            (m_params.testType == TestType::NEVER_TRUE_GUARD && i != 0u) ? defaultValue : goodValue;

        if (results[i] != defaultValue)
        {
            log << tcu::TestLog::Message << "Garbage dispatch result " << i << " expected " << defaultValue
                << ", but was " << results[i] << tcu::TestLog::EndMessage;
            fail = true;
        }
        if (results[invocationCount + i] != validValue)
        {
            log << tcu::TestLog::Message << "Valid dispatch result " << i << " expected " << validValue << ", but was "
                << results[invocationCount + i] << tcu::TestLog::EndMessage;
            fail = true;
        }
    }

    if (fail)
        return tcu::TestStatus::fail("Fail");

    return tcu::TestStatus::pass("Pass");
}

class UboBranchTestInstance : public vkt::TestInstance
{
public:
    UboBranchTestInstance(Context &context) : vkt::TestInstance(context)
    {
    }
    virtual ~UboBranchTestInstance() = default;

    tcu::TestStatus iterate() override;
};

tcu::TestStatus UboBranchTestInstance::iterate()
{
    const auto &vkd       = m_context.getDeviceInterface();
    const auto device     = m_context.getDevice();
    auto &allocator       = m_context.getDefaultAllocator();
    const auto queue      = m_context.getUniversalQueue();
    const auto queueIndex = m_context.getUniversalQueueFamilyIndex();
    tcu::TestLog &log     = m_context.getTestContext().getLog();

    const uint32_t invocationCount = 64u;
    const uint32_t defaultValue    = 0xAu;
    const uint32_t goodValue       = 0x600DF00Du;

    const VkDeviceSize resultSize = invocationCount * sizeof(uint32_t);
    const VkDeviceSize unifSize   = 16u * sizeof(tcu::UVec4);

    BufferWithMemory resultBuffer(vkd, device, allocator,
                                  makeBufferCreateInfo(2u * resultSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
                                  MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    std::memset(resultBuffer.getAllocation().getHostPtr(), 0, static_cast<size_t>(2u * resultSize));
    flushAlloc(vkd, device, resultBuffer.getAllocation());

    BufferWithMemory unifBuffer(vkd, device, allocator,
                                makeBufferCreateInfo(unifSize, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                                                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                   VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
                                MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    uint32_t *unifData = static_cast<uint32_t *>(unifBuffer.getAllocation().getHostPtr());
    std::memset(unifData, 0, static_cast<size_t>(unifSize));
    unifData[0] = goodValue;
    flushAlloc(vkd, device, unifBuffer.getAllocation());

    const VkDeviceAddress resultAddress = getBufferDeviceAddress(vkd, device, *resultBuffer);
    const VkDeviceAddress unifAddress   = getBufferDeviceAddress(vkd, device, *unifBuffer);

    PushData garbagePushData;
    std::memset(&garbagePushData, 0xff, sizeof(garbagePushData));
    garbagePushData.resultAddress = resultAddress;

    PushData validPushData;
    std::memset(&validPushData, 0, sizeof(validPushData));
    validPushData.resultAddress = resultAddress + resultSize;
    validPushData.unifAddress   = unifAddress;

    const auto &heapProperties = m_context.getDescriptorHeapPropertiesEXT();
    const VkDeviceSize heapUserSize =
        alignUp(heapProperties.bufferDescriptorSize, heapProperties.resourceHeapAlignment);
    const VkDeviceSize heapSize = heapUserSize + heapProperties.minResourceHeapReservedRange;

    VkBufferUsageFlags2CreateInfoKHR heapUsage = initVulkanStructure();
    heapUsage.usage = VK_BUFFER_USAGE_2_DESCRIPTOR_HEAP_BIT_EXT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT_KHR;

    VkBufferCreateInfo heapCreateInfo = initVulkanStructure(&heapUsage);
    heapCreateInfo.size               = heapSize;

    de::MovePtr<BufferWithMemory> condBuffers[2];
    de::MovePtr<BufferWithMemory> heapBuffers[2];
    VkBindHeapInfoEXT heapInfos[2];
    for (uint32_t i = 0; i < 2u; ++i)
    {
        condBuffers[i] = de::MovePtr<BufferWithMemory>(
            new BufferWithMemory(vkd, device, allocator,
                                 makeBufferCreateInfo(sizeof(uint32_t), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                                                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
                                 MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress));
        *static_cast<uint32_t *>(condBuffers[i]->getAllocation().getHostPtr()) = i;
        flushAlloc(vkd, device, condBuffers[i]->getAllocation());

        heapBuffers[i] = de::MovePtr<BufferWithMemory>(new BufferWithMemory(
            vkd, device, allocator, heapCreateInfo, MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress));

        VkDeviceAddressRangeEXT condRange{};
        condRange.address = getBufferDeviceAddress(vkd, device, condBuffers[i]->get());
        condRange.size    = sizeof(uint32_t);

        VkResourceDescriptorInfoEXT condDescriptorInfo = initVulkanStructure();
        condDescriptorInfo.type                        = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        condDescriptorInfo.data.pAddressRange          = &condRange;

        VkHostAddressRangeEXT condDescriptor{};
        condDescriptor.address = heapBuffers[i]->getAllocation().getHostPtr();
        condDescriptor.size    = static_cast<size_t>(heapProperties.bufferDescriptorSize);
        VK_CHECK(vkd.writeResourceDescriptorsEXT(device, 1u, &condDescriptorInfo, &condDescriptor));
        flushAlloc(vkd, device, heapBuffers[i]->getAllocation());

        heapInfos[i]                     = initVulkanStructure();
        heapInfos[i].heapRange.address   = getBufferDeviceAddress(vkd, device, heapBuffers[i]->get());
        heapInfos[i].heapRange.size      = heapSize;
        heapInfos[i].reservedRangeOffset = heapUserSize;
        heapInfos[i].reservedRangeSize   = heapProperties.minResourceHeapReservedRange;
    }

    VkDescriptorSetAndBindingMappingEXT mappings[3];
    mappings[0]                                      = initVulkanStructure();
    mappings[0].descriptorSet                        = 0u;
    mappings[0].firstBinding                         = 0u;
    mappings[0].bindingCount                         = 1u;
    mappings[0].resourceMask                         = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    mappings[0].source                               = VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT;
    mappings[0].sourceData.pushAddressOffset         = 0u;
    mappings[1]                                      = initVulkanStructure();
    mappings[1].descriptorSet                        = 0u;
    mappings[1].firstBinding                         = 1u;
    mappings[1].bindingCount                         = 1u;
    mappings[1].resourceMask                         = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    mappings[1].source                               = VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT;
    mappings[1].sourceData.pushAddressOffset         = static_cast<uint32_t>(sizeof(VkDeviceAddress));
    mappings[2]                                      = initVulkanStructure();
    mappings[2].descriptorSet                        = 0u;
    mappings[2].firstBinding                         = 2u;
    mappings[2].bindingCount                         = 1u;
    mappings[2].resourceMask                         = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    mappings[2].source                               = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_CONSTANT_OFFSET_EXT;
    mappings[2].sourceData.constantOffset.heapOffset = 0u;

    VkShaderDescriptorSetAndBindingMappingInfoEXT mappingInfo = initVulkanStructure();
    mappingInfo.mappingCount                                  = 3u;
    mappingInfo.pMappings                                     = mappings;

    VkPipelineCreateFlags2CreateInfoKHR pipelineFlags = initVulkanStructure();
    pipelineFlags.flags                               = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT;

    const auto shaderModule = createShaderModule(vkd, device, m_context.getBinaryCollection().get("comp"));

    VkComputePipelineCreateInfo pipelineCreateInfo = initVulkanStructure(&pipelineFlags);
    pipelineCreateInfo.stage                       = initVulkanStructure(&mappingInfo);
    pipelineCreateInfo.stage.stage                 = VK_SHADER_STAGE_COMPUTE_BIT;
    pipelineCreateInfo.stage.module                = *shaderModule;
    pipelineCreateInfo.stage.pName                 = "main";
    const auto pipeline = createComputePipeline(vkd, device, VK_NULL_HANDLE, &pipelineCreateInfo);

    VkPushDataInfoEXT garbagePushDataInfo = initVulkanStructure();
    garbagePushDataInfo.offset            = 0u;
    garbagePushDataInfo.data.address      = &garbagePushData;
    garbagePushDataInfo.data.size         = sizeof(garbagePushData);

    VkPushDataInfoEXT validPushDataInfo = initVulkanStructure();
    validPushDataInfo.offset            = 0u;
    validPushDataInfo.data.address      = &validPushData;
    validPushDataInfo.data.size         = sizeof(validPushData);

    const auto cmdPool   = makeCommandPool(vkd, device, queueIndex);
    const auto cmdBuffer = allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vkd, *cmdBuffer);
    vkd.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
    vkd.cmdBindResourceHeapEXT(*cmdBuffer, &heapInfos[0]);
    vkd.cmdPushDataEXT(*cmdBuffer, &garbagePushDataInfo);
    vkd.cmdDispatch(*cmdBuffer, 1u, 1u, 1u);
    vkd.cmdBindResourceHeapEXT(*cmdBuffer, &heapInfos[1]);
    vkd.cmdPushDataEXT(*cmdBuffer, &validPushDataInfo);
    vkd.cmdDispatch(*cmdBuffer, 1u, 1u, 1u);
    const auto barrier = makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
    cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             &barrier);
    endCommandBuffer(vkd, *cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, *cmdBuffer);

    invalidateAlloc(vkd, device, resultBuffer.getAllocation());

    const uint32_t *results = static_cast<const uint32_t *>(resultBuffer.getAllocation().getHostPtr());

    bool fail = false;
    for (uint32_t i = 0; i < invocationCount; ++i)
    {
        if (results[i] != defaultValue)
        {
            log << tcu::TestLog::Message << "Garbage dispatch result " << i << " expected " << defaultValue
                << ", but was " << results[i] << tcu::TestLog::EndMessage;
            fail = true;
        }
        if (results[invocationCount + i] != goodValue)
        {
            log << tcu::TestLog::Message << "Valid dispatch result " << i << " expected " << goodValue << ", but was "
                << results[invocationCount + i] << tcu::TestLog::EndMessage;
            fail = true;
        }
    }

    if (fail)
        return tcu::TestStatus::fail("Fail");

    return tcu::TestStatus::pass("Pass");
}

class EmptyDispatchTestInstance : public vkt::TestInstance
{
public:
    EmptyDispatchTestInstance(Context &context, const TestParams &params) : vkt::TestInstance(context), m_params(params)
    {
    }
    virtual ~EmptyDispatchTestInstance() = default;

    tcu::TestStatus iterate() override;

private:
    const TestParams m_params;
};

tcu::TestStatus EmptyDispatchTestInstance::iterate()
{
    const auto &vkd       = m_context.getDeviceInterface();
    const auto device     = m_context.getDevice();
    auto &allocator       = m_context.getDefaultAllocator();
    const auto queue      = m_context.getUniversalQueue();
    const auto queueIndex = m_context.getUniversalQueueFamilyIndex();
    tcu::TestLog &log     = m_context.getTestContext().getLog();

    const uint32_t invocationCount = 64u;
    const uint32_t goodValue       = 0x600DF00Du;

    const VkDeviceSize resultSize = invocationCount * sizeof(uint32_t);
    const VkDeviceSize unifSize   = 16u * sizeof(tcu::UVec4);

    BufferWithMemory resultBuffer(vkd, device, allocator,
                                  makeBufferCreateInfo(2u * resultSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
                                  MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    std::memset(resultBuffer.getAllocation().getHostPtr(), 0, static_cast<size_t>(2u * resultSize));
    flushAlloc(vkd, device, resultBuffer.getAllocation());

    BufferWithMemory unifBuffer(
        vkd, device, allocator,
        makeBufferCreateInfo(unifSize, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
        MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    uint32_t *unifData = static_cast<uint32_t *>(unifBuffer.getAllocation().getHostPtr());
    std::memset(unifData, 0, static_cast<size_t>(unifSize));
    unifData[0] = goodValue;
    flushAlloc(vkd, device, unifBuffer.getAllocation());

    const VkDispatchIndirectCommand indirectCommand = {0u, 0u, 0u};
    BufferWithMemory indirectBuffer(vkd, device, allocator,
                                    makeBufferCreateInfo(sizeof(indirectCommand), VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT),
                                    MemoryRequirement::HostVisible);
    std::memcpy(indirectBuffer.getAllocation().getHostPtr(), &indirectCommand, sizeof(indirectCommand));
    flushAlloc(vkd, device, indirectBuffer.getAllocation());

    const VkDeviceAddress resultAddress = getBufferDeviceAddress(vkd, device, *resultBuffer);
    const VkDeviceAddress unifAddress   = getBufferDeviceAddress(vkd, device, *unifBuffer);

    PushData garbagePushData;
    std::memset(&garbagePushData, 0xff, sizeof(garbagePushData));
    garbagePushData.resultAddress = resultAddress;

    PushData validPushData;
    std::memset(&validPushData, 0, sizeof(validPushData));
    validPushData.resultAddress = resultAddress + resultSize;
    validPushData.unifAddress   = unifAddress;

    VkDescriptorSetAndBindingMappingEXT mappings[2];
    mappings[0]                              = initVulkanStructure();
    mappings[0].descriptorSet                = 0u;
    mappings[0].firstBinding                 = 0u;
    mappings[0].bindingCount                 = 1u;
    mappings[0].resourceMask                 = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    mappings[0].source                       = VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT;
    mappings[0].sourceData.pushAddressOffset = 0u;
    mappings[1]                              = initVulkanStructure();
    mappings[1].descriptorSet                = 0u;
    mappings[1].firstBinding                 = 1u;
    mappings[1].bindingCount                 = 1u;
    mappings[1].resourceMask                 = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    mappings[1].source                       = VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT;
    mappings[1].sourceData.pushAddressOffset = static_cast<uint32_t>(sizeof(VkDeviceAddress));

    VkShaderDescriptorSetAndBindingMappingInfoEXT mappingInfo = initVulkanStructure();
    mappingInfo.mappingCount                                  = 2u;
    mappingInfo.pMappings                                     = mappings;

    VkPipelineCreateFlags2CreateInfoKHR pipelineFlags = initVulkanStructure();
    pipelineFlags.flags                               = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT;
    if (m_params.testType == TestType::DISPATCH_BASE_ZERO)
        pipelineFlags.flags |= VK_PIPELINE_CREATE_2_DISPATCH_BASE_BIT_KHR;

    const auto shaderModule = createShaderModule(vkd, device, m_context.getBinaryCollection().get("comp"));

    VkComputePipelineCreateInfo pipelineCreateInfo = initVulkanStructure(&pipelineFlags);
    pipelineCreateInfo.stage                       = initVulkanStructure(&mappingInfo);
    pipelineCreateInfo.stage.stage                 = VK_SHADER_STAGE_COMPUTE_BIT;
    pipelineCreateInfo.stage.module                = *shaderModule;
    pipelineCreateInfo.stage.pName                 = "main";
    const auto pipeline = createComputePipeline(vkd, device, VK_NULL_HANDLE, &pipelineCreateInfo);

    VkPushDataInfoEXT garbagePushDataInfo = initVulkanStructure();
    garbagePushDataInfo.offset            = 0u;
    garbagePushDataInfo.data.address      = &garbagePushData;
    garbagePushDataInfo.data.size         = sizeof(garbagePushData);

    VkPushDataInfoEXT validPushDataInfo = initVulkanStructure();
    validPushDataInfo.offset            = 0u;
    validPushDataInfo.data.address      = &validPushData;
    validPushDataInfo.data.size         = sizeof(validPushData);

    const auto cmdPool   = makeCommandPool(vkd, device, queueIndex);
    const auto cmdBuffer = allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vkd, *cmdBuffer);
    vkd.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
    vkd.cmdPushDataEXT(*cmdBuffer, &garbagePushDataInfo);
    if (m_params.testType == TestType::DISPATCH_ZERO)
        vkd.cmdDispatch(*cmdBuffer, 0u, 0u, 0u);
    else if (m_params.testType == TestType::DISPATCH_ZERO_X)
        vkd.cmdDispatch(*cmdBuffer, 0u, 1u, 1u);
    else if (m_params.testType == TestType::DISPATCH_INDIRECT_ZERO)
        vkd.cmdDispatchIndirect(*cmdBuffer, *indirectBuffer, 0u);
    else if (m_params.testType == TestType::DISPATCH_BASE_ZERO)
        vkd.cmdDispatchBase(*cmdBuffer, 1u, 1u, 1u, 0u, 0u, 0u);
    vkd.cmdPushDataEXT(*cmdBuffer, &validPushDataInfo);
    vkd.cmdDispatch(*cmdBuffer, 1u, 1u, 1u);
    const auto barrier = makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
    cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             &barrier);
    endCommandBuffer(vkd, *cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, *cmdBuffer);

    invalidateAlloc(vkd, device, resultBuffer.getAllocation());

    const uint32_t *results = static_cast<const uint32_t *>(resultBuffer.getAllocation().getHostPtr());

    bool fail = false;
    for (uint32_t i = 0; i < invocationCount; ++i)
    {
        if (results[i] != 0u)
        {
            log << tcu::TestLog::Message << "Garbage dispatch result " << i << " expected 0, but was " << results[i]
                << tcu::TestLog::EndMessage;
            fail = true;
        }
        if (results[invocationCount + i] != goodValue)
        {
            log << tcu::TestLog::Message << "Valid dispatch result " << i << " expected " << goodValue << ", but was "
                << results[invocationCount + i] << tcu::TestLog::EndMessage;
            fail = true;
        }
    }

    if (fail)
        return tcu::TestStatus::fail("Fail");

    return tcu::TestStatus::pass("Pass");
}

class OutOfBoundsTestInstance : public vkt::TestInstance
{
public:
    OutOfBoundsTestInstance(Context &context) : vkt::TestInstance(context)
    {
    }
    virtual ~OutOfBoundsTestInstance() = default;

    tcu::TestStatus iterate() override;
};

tcu::TestStatus OutOfBoundsTestInstance::iterate()
{
    const auto &vki           = m_context.getInstanceInterface();
    const auto physicalDevice = m_context.getPhysicalDevice();
    const auto &vkd           = m_context.getDeviceInterface();
    const auto device         = m_context.getDevice();
    auto &allocator           = m_context.getDefaultAllocator();
    const auto queue          = m_context.getUniversalQueue();
    const auto queueIndex     = m_context.getUniversalQueueFamilyIndex();
    tcu::TestLog &log         = m_context.getTestContext().getLog();

    const uint32_t invocationCount = 64u;
    const uint32_t goodValue       = 0x600DF00Du;

    const VkDeviceSize resultSize = invocationCount * sizeof(uint32_t);
    const VkDeviceSize unifSize   = 4096u * sizeof(tcu::UVec4);
    const VkDeviceSize smallSize  = sizeof(tcu::UVec4);
    const VkDeviceSize memorySize = unifSize;

    BufferWithMemory resultBuffer(vkd, device, allocator,
                                  makeBufferCreateInfo(2u * resultSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
                                  MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    std::memset(resultBuffer.getAllocation().getHostPtr(), 0, static_cast<size_t>(2u * resultSize));
    flushAlloc(vkd, device, resultBuffer.getAllocation());

    BufferWithMemory unifBuffer(
        vkd, device, allocator,
        makeBufferCreateInfo(unifSize, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
        MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    uint32_t *unifData = static_cast<uint32_t *>(unifBuffer.getAllocation().getHostPtr());
    std::memset(unifData, 0, static_cast<size_t>(unifSize));
    unifData[0] = goodValue;
    flushAlloc(vkd, device, unifBuffer.getAllocation());

    const VkBufferCreateInfo smallCreateInfo =
        makeBufferCreateInfo(smallSize, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    const auto smallBuffer                  = createBuffer(vkd, device, &smallCreateInfo);
    const VkMemoryRequirements requirements = getBufferMemoryRequirements(vkd, device, *smallBuffer);
    const VkDeviceSize smallOffset          = memorySize - alignUp(requirements.size, requirements.alignment);

    VkMemoryAllocateFlagsInfo allocateFlags = initVulkanStructure();
    allocateFlags.flags                     = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;

    VkMemoryAllocateInfo allocateInfo = initVulkanStructure(&allocateFlags);
    allocateInfo.allocationSize       = memorySize;
    allocateInfo.memoryTypeIndex =
        selectMatchingMemoryType(getPhysicalDeviceMemoryProperties(vki, physicalDevice), requirements.memoryTypeBits,
                                 MemoryRequirement::HostVisible);
    const auto smallMemory = allocateMemory(vkd, device, &allocateInfo);
    VK_CHECK(vkd.bindBufferMemory(device, *smallBuffer, *smallMemory, smallOffset));

    void *smallData = nullptr;
    VK_CHECK(vkd.mapMemory(device, *smallMemory, 0u, VK_WHOLE_SIZE, 0u, &smallData));
    std::memset(smallData, 0, static_cast<size_t>(memorySize));
    std::memcpy(static_cast<uint8_t *>(smallData) + smallOffset, &goodValue, sizeof(goodValue));
    flushMappedMemoryRange(vkd, device, *smallMemory, 0u, VK_WHOLE_SIZE);
    vkd.unmapMemory(device, *smallMemory);

    const VkDeviceAddress resultAddress = getBufferDeviceAddress(vkd, device, *resultBuffer);

    PushData garbagePushData;
    std::memset(&garbagePushData, 0xff, sizeof(garbagePushData));
    garbagePushData.resultAddress = resultAddress;
    garbagePushData.unifAddress   = getBufferDeviceAddress(vkd, device, *smallBuffer);
    garbagePushData.cond          = 0u;

    PushData validPushData;
    std::memset(&validPushData, 0, sizeof(validPushData));
    validPushData.resultAddress = resultAddress + resultSize;
    validPushData.unifAddress   = getBufferDeviceAddress(vkd, device, *unifBuffer);
    validPushData.cond          = 1u;
    validPushData.index         = 4095u;

    VkDescriptorSetAndBindingMappingEXT mappings[2];
    mappings[0]                              = initVulkanStructure();
    mappings[0].descriptorSet                = 0u;
    mappings[0].firstBinding                 = 0u;
    mappings[0].bindingCount                 = 1u;
    mappings[0].resourceMask                 = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    mappings[0].source                       = VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT;
    mappings[0].sourceData.pushAddressOffset = 0u;
    mappings[1]                              = initVulkanStructure();
    mappings[1].descriptorSet                = 0u;
    mappings[1].firstBinding                 = 1u;
    mappings[1].bindingCount                 = 1u;
    mappings[1].resourceMask                 = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    mappings[1].source                       = VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT;
    mappings[1].sourceData.pushAddressOffset = static_cast<uint32_t>(sizeof(VkDeviceAddress));

    VkShaderDescriptorSetAndBindingMappingInfoEXT mappingInfo = initVulkanStructure();
    mappingInfo.mappingCount                                  = 2u;
    mappingInfo.pMappings                                     = mappings;

    VkPipelineCreateFlags2CreateInfoKHR pipelineFlags = initVulkanStructure();
    pipelineFlags.flags                               = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT;

    const auto shaderModule = createShaderModule(vkd, device, m_context.getBinaryCollection().get("comp"));

    VkComputePipelineCreateInfo pipelineCreateInfo = initVulkanStructure(&pipelineFlags);
    pipelineCreateInfo.stage                       = initVulkanStructure(&mappingInfo);
    pipelineCreateInfo.stage.stage                 = VK_SHADER_STAGE_COMPUTE_BIT;
    pipelineCreateInfo.stage.module                = *shaderModule;
    pipelineCreateInfo.stage.pName                 = "main";
    const auto pipeline = createComputePipeline(vkd, device, VK_NULL_HANDLE, &pipelineCreateInfo);

    VkPushDataInfoEXT garbagePushDataInfo = initVulkanStructure();
    garbagePushDataInfo.offset            = 0u;
    garbagePushDataInfo.data.address      = &garbagePushData;
    garbagePushDataInfo.data.size         = sizeof(garbagePushData);

    VkPushDataInfoEXT validPushDataInfo = initVulkanStructure();
    validPushDataInfo.offset            = 0u;
    validPushDataInfo.data.address      = &validPushData;
    validPushDataInfo.data.size         = sizeof(validPushData);

    const auto cmdPool   = makeCommandPool(vkd, device, queueIndex);
    const auto cmdBuffer = allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vkd, *cmdBuffer);
    vkd.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
    vkd.cmdPushDataEXT(*cmdBuffer, &garbagePushDataInfo);
    vkd.cmdDispatch(*cmdBuffer, 1u, 1u, 1u);
    vkd.cmdPushDataEXT(*cmdBuffer, &validPushDataInfo);
    vkd.cmdDispatch(*cmdBuffer, 1u, 1u, 1u);
    const auto barrier = makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
    cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             &barrier);
    endCommandBuffer(vkd, *cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, *cmdBuffer);

    invalidateAlloc(vkd, device, resultBuffer.getAllocation());

    const uint32_t *results = static_cast<const uint32_t *>(resultBuffer.getAllocation().getHostPtr());

    bool fail = false;
    for (uint32_t i = 0; i < invocationCount; ++i)
    {
        if (results[i] != goodValue)
        {
            log << tcu::TestLog::Message << "Garbage dispatch result " << i << " expected " << goodValue << ", but was "
                << results[i] << tcu::TestLog::EndMessage;
            fail = true;
        }
        if (results[invocationCount + i] != goodValue)
        {
            log << tcu::TestLog::Message << "Valid dispatch result " << i << " expected " << goodValue << ", but was "
                << results[invocationCount + i] << tcu::TestLog::EndMessage;
            fail = true;
        }
    }

    if (fail)
        return tcu::TestStatus::fail("Fail");

    return tcu::TestStatus::pass("Pass");
}

class PreloadTestCase : public vkt::TestCase
{
public:
    PreloadTestCase(tcu::TestContext &testCtx, const std::string &name, const TestParams &params)
        : vkt::TestCase(testCtx, name)
        , m_params(params)
    {
    }
    virtual ~PreloadTestCase() = default;

    void initPrograms(SourceCollections &programCollection) const override;
    void checkSupport(Context &context) const override;
    TestInstance *createInstance(Context &context) const override
    {
        if (m_params.testType == TestType::UBO_BRANCH)
            return new UboBranchTestInstance(context);
        if (isEmptyDispatch(m_params.testType))
            return new EmptyDispatchTestInstance(context, m_params);
        if (isOutOfBounds(m_params.testType))
            return new OutOfBoundsTestInstance(context);

        return new PreloadTestInstance(context, m_params);
    }

private:
    const TestParams m_params;
};

void PreloadTestCase::initPrograms(SourceCollections &programCollection) const
{
    std::string comp = R"(#version 460
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) buffer Out {
    uint v[64];
} result;

)";
    comp += m_params.readonlySsbo ? "layout(set = 0, binding = 1) readonly buffer G {\n" :
                                    "layout(set = 0, binding = 1) readonly uniform G {\n";
    comp += isOutOfBounds(m_params.testType) ? "    uvec4 v[4096];\n" : "    uvec4 v[16];\n";
    comp += R"(} g;

layout(push_constant) uniform PC {
    layout(offset=16) uint cond;
    uint count;
    uint index;
} pc;
)";

    if (m_params.testType == TestType::PUSH_DATA_BRANCH)
    {
        comp += R"(
void main() {
    uint r = 0xA;
    if (pc.cond != 0) {
        r = g.v[0].x;
    }
    result.v[gl_LocalInvocationIndex] = r;
}
)";
    }
    else if (m_params.testType == TestType::UBO_BRANCH)
    {
        comp += R"(
layout(set = 0, binding = 2) readonly uniform C {
    uint cond;
} c;

void main() {
    uint r = 0xA;
    if (c.cond != 0) {
        r = g.v[0].x;
    }
    result.v[gl_LocalInvocationIndex] = r;
}
)";
    }
    else if (m_params.testType == TestType::ZERO_TRIP_LOOP)
    {
        comp += R"(
void main() {
    uint r = 0xA;
    for (uint i = 0; i < pc.count; ++i) {
        r = g.v[i].x;
    }
    result.v[gl_LocalInvocationIndex] = r;
}
)";
    }
    else if (m_params.testType == TestType::EARLY_RETURN)
    {
        comp += R"(
void main() {
    result.v[gl_LocalInvocationIndex] = 0xA;
    if (pc.cond == 0) {
        return;
    }
    result.v[gl_LocalInvocationIndex] = g.v[0].x;
}
)";
    }
    else if (m_params.testType == TestType::INVOCATION_ID_GUARD)
    {
        comp += R"(
void main() {
    uint r = 0xA;
    if (gl_GlobalInvocationID.x < pc.count) {
        r = g.v[0].x;
    }
    result.v[gl_LocalInvocationIndex] = r;
}
)";
    }
    else if (m_params.testType == TestType::CONDITIONAL_FUNCTION_CALL)
    {
        comp += R"(
uint readG() {
    return g.v[0].x;
}

void main() {
    uint r = 0xA;
    if (pc.cond != 0) {
        r = readG();
    }
    result.v[gl_LocalInvocationIndex] = r;
}
)";
    }
    else if (m_params.testType == TestType::NEVER_TRUE_GUARD)
    {
        comp += R"(
void main() {
    uint r = 0xA;
    if (gl_LocalInvocationIndex == pc.index) {
        r = g.v[0].x;
    }
    result.v[gl_LocalInvocationIndex] = r;
}
)";
    }
    else if (isEmptyDispatch(m_params.testType) || m_params.testType == TestType::DECLARED_BLOCK_TOO_LARGE)
    {
        comp += R"(
void main() {
    result.v[gl_LocalInvocationIndex] = g.v[0].x;
}
)";
    }
    else if (m_params.testType == TestType::FAR_CONSTANT_OFFSET)
    {
        comp += R"(
void main() {
    uint r = g.v[0].x;
    if (pc.cond != 0) {
        r += g.v[4095].x;
    }
    result.v[gl_LocalInvocationIndex] = r;
}
)";
    }
    else if (m_params.testType == TestType::FAR_DYNAMIC_INDEX)
    {
        comp += R"(
void main() {
    uint r = g.v[0].x;
    if (pc.cond != 0) {
        r += g.v[pc.index].x;
    }
    result.v[gl_LocalInvocationIndex] = r;
}
)";
    }

    programCollection.glslSources.add("comp") << glu::ComputeSource(comp);
}

void PreloadTestCase::checkSupport(Context &context) const
{
    context.requireDeviceFunctionality("VK_EXT_descriptor_heap");
}

de::MovePtr<BufferWithMemory> createHeap(const DeviceInterface &vkd, VkDevice device, Allocator &allocator,
                                         VkDeviceSize userSize, VkDeviceSize reservedSize, VkBindHeapInfoEXT &bindInfo)
{
    VkBufferUsageFlags2CreateInfoKHR heapUsage = initVulkanStructure();
    heapUsage.usage = VK_BUFFER_USAGE_2_DESCRIPTOR_HEAP_BIT_EXT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT_KHR;

    VkBufferCreateInfo heapCreateInfo = initVulkanStructure(&heapUsage);
    heapCreateInfo.size               = userSize + reservedSize;

    de::MovePtr<BufferWithMemory> heap(new BufferWithMemory(
        vkd, device, allocator, heapCreateInfo, MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress));

    bindInfo                     = initVulkanStructure();
    bindInfo.heapRange.address   = getBufferDeviceAddress(vkd, device, heap->get());
    bindInfo.heapRange.size      = heapCreateInfo.size;
    bindInfo.reservedRangeOffset = userSize;
    bindInfo.reservedRangeSize   = reservedSize;

    return heap;
}

VkFormat getDepthStencilFormat(const InstanceInterface &vki, VkPhysicalDevice physicalDevice)
{
    const VkFormatProperties formatProperties =
        getPhysicalDeviceFormatProperties(vki, physicalDevice, VK_FORMAT_D24_UNORM_S8_UINT);
    if (formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
        return VK_FORMAT_D24_UNORM_S8_UINT;

    return VK_FORMAT_D32_SFLOAT_S8_UINT;
}

class GraphicsTestInstance : public vkt::TestInstance
{
public:
    GraphicsTestInstance(Context &context, const GraphicsTestParams &params)
        : vkt::TestInstance(context)
        , m_params(params)
    {
    }
    virtual ~GraphicsTestInstance() = default;

    tcu::TestStatus iterate() override;

private:
    const GraphicsTestParams m_params;
};

tcu::TestStatus GraphicsTestInstance::iterate()
{
    const auto &vki           = m_context.getInstanceInterface();
    const auto physicalDevice = m_context.getPhysicalDevice();
    const auto &vkd           = m_context.getDeviceInterface();
    const auto device         = m_context.getDevice();
    auto &allocator           = m_context.getDefaultAllocator();
    const auto queue          = m_context.getUniversalQueue();
    const auto queueIndex     = m_context.getUniversalQueueFamilyIndex();
    tcu::TestLog &log         = m_context.getTestContext().getLog();

    const GraphicsTestType testType = m_params.testType;
    const bool texture              = m_params.resourceType == ResourceType::TEXTURE;
    const bool meshShader           = testType == GraphicsTestType::TASK_EMITS_NO_MESH_TASKS;
    const bool geometryShader       = testType == GraphicsTestType::GEOMETRY_EMITS_NO_PRIMITIVES;

    const uint32_t size          = 32u;
    const uint32_t defaultValue  = 0xAu;
    const uint32_t goodValue     = 0x600DF00Du;
    const uint32_t expectedValue = texture ? 0x3F800000u : goodValue;

    const VkFormat colorFormat = VK_FORMAT_R32_UINT;
    const VkFormat dsFormat    = getDepthStencilFormat(vki, physicalDevice);

    VkImageCreateInfo imageCreateInfo = initVulkanStructure();
    imageCreateInfo.imageType         = VK_IMAGE_TYPE_2D;
    imageCreateInfo.format            = colorFormat;
    imageCreateInfo.extent            = makeExtent3D(size, size, 1u);
    imageCreateInfo.mipLevels         = 1u;
    imageCreateInfo.arrayLayers       = 1u;
    imageCreateInfo.samples           = VK_SAMPLE_COUNT_1_BIT;
    imageCreateInfo.tiling            = VK_IMAGE_TILING_OPTIMAL;
    imageCreateInfo.usage             = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ImageWithMemory colorImage(vkd, device, allocator, imageCreateInfo, MemoryRequirement::Any);

    imageCreateInfo.format = dsFormat;
    imageCreateInfo.usage  = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    ImageWithMemory dsImage(vkd, device, allocator, imageCreateInfo, MemoryRequirement::Any);

    const VkImageSubresourceRange colorRange = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const VkImageSubresourceRange dsRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u, 0u, 1u);
    const auto colorView = makeImageView(vkd, device, *colorImage, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorRange);
    const auto dsView    = makeImageView(vkd, device, *dsImage, VK_IMAGE_VIEW_TYPE_2D, dsFormat, dsRange);

    BufferWithMemory resultBuffer(
        vkd, device, allocator, makeBufferCreateInfo(size * size * sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        MemoryRequirement::HostVisible);

    const VkDeviceSize unifSize = 16u * sizeof(tcu::UVec4);
    BufferWithMemory unifBuffer(
        vkd, device, allocator,
        makeBufferCreateInfo(unifSize, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
        MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    uint32_t *unifData = static_cast<uint32_t *>(unifBuffer.getAllocation().getHostPtr());
    std::memset(unifData, 0, static_cast<size_t>(unifSize));
    unifData[0] = goodValue;
    flushAlloc(vkd, device, unifBuffer.getAllocation());

    const uint32_t indices[] = {0u, 0u, 0u};
    BufferWithMemory indexBuffer(vkd, device, allocator,
                                 makeBufferCreateInfo(sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT),
                                 MemoryRequirement::HostVisible);
    std::memcpy(indexBuffer.getAllocation().getHostPtr(), indices, sizeof(indices));
    flushAlloc(vkd, device, indexBuffer.getAllocation());

    const VkDeviceSize countOffset = sizeof(VkDrawIndexedIndirectCommand);
    BufferWithMemory indirectBuffer(
        vkd, device, allocator,
        makeBufferCreateInfo(countOffset + sizeof(uint32_t), VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT),
        MemoryRequirement::HostVisible);
    uint8_t *indirectData = static_cast<uint8_t *>(indirectBuffer.getAllocation().getHostPtr());
    std::memset(indirectData, 0, static_cast<size_t>(countOffset + sizeof(uint32_t)));
    if (testType == GraphicsTestType::DRAW_INDIRECT_COUNT_ZERO)
    {
        const VkDrawIndirectCommand drawCommand = {3u, 1u, 0u, 0u};
        std::memcpy(indirectData, &drawCommand, sizeof(drawCommand));
    }
    else if (testType == GraphicsTestType::DRAW_INDEXED_INDIRECT_ZERO)
    {
        const VkDrawIndexedIndirectCommand drawCommand = {0u, 1u, 0u, 0, 0u};
        std::memcpy(indirectData, &drawCommand, sizeof(drawCommand));
    }
    flushAlloc(vkd, device, indirectBuffer.getAllocation());

    const VkImageSubresourceRange textureRange = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    de::MovePtr<ImageWithMemory> textureImage;
    de::MovePtr<BufferWithMemory> resourceHeaps[2];
    de::MovePtr<BufferWithMemory> samplerHeaps[2];
    VkBindHeapInfoEXT resourceHeapInfos[2];
    VkBindHeapInfoEXT samplerHeapInfos[2];
    if (texture)
    {
        imageCreateInfo.format = VK_FORMAT_R32_SFLOAT;
        imageCreateInfo.extent = makeExtent3D(1u, 1u, 1u);
        imageCreateInfo.usage  = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        textureImage           = de::MovePtr<ImageWithMemory>(
            new ImageWithMemory(vkd, device, allocator, imageCreateInfo, MemoryRequirement::Any));

        const auto &heapProperties = m_context.getDescriptorHeapPropertiesEXT();
        const VkDeviceSize resourceHeapUserSize =
            alignUp(heapProperties.imageDescriptorSize, heapProperties.resourceHeapAlignment);
        const VkDeviceSize samplerHeapUserSize =
            alignUp(heapProperties.samplerDescriptorSize, heapProperties.samplerHeapAlignment);

        for (uint32_t i = 0; i < 2u; ++i)
        {
            resourceHeaps[i] = createHeap(vkd, device, allocator, resourceHeapUserSize,
                                          heapProperties.minResourceHeapReservedRange, resourceHeapInfos[i]);
            samplerHeaps[i]  = createHeap(vkd, device, allocator, samplerHeapUserSize,
                                          heapProperties.minSamplerHeapReservedRange, samplerHeapInfos[i]);
        }

        std::memset(resourceHeaps[0]->getAllocation().getHostPtr(), 0xff,
                    static_cast<size_t>(heapProperties.imageDescriptorSize));
        std::memset(samplerHeaps[0]->getAllocation().getHostPtr(), 0xff,
                    static_cast<size_t>(heapProperties.samplerDescriptorSize));

        VkImageViewCreateInfo textureViewCreateInfo = initVulkanStructure();
        textureViewCreateInfo.image                 = **textureImage;
        textureViewCreateInfo.viewType              = VK_IMAGE_VIEW_TYPE_2D;
        textureViewCreateInfo.format                = VK_FORMAT_R32_SFLOAT;
        textureViewCreateInfo.components            = makeComponentMappingIdentity();
        textureViewCreateInfo.subresourceRange      = textureRange;

        VkImageDescriptorInfoEXT textureInfo = initVulkanStructure();
        textureInfo.pView                    = &textureViewCreateInfo;
        textureInfo.layout                   = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkResourceDescriptorInfoEXT textureDescriptorInfo = initVulkanStructure();
        textureDescriptorInfo.type                        = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        textureDescriptorInfo.data.pImage                 = &textureInfo;

        VkHostAddressRangeEXT textureDescriptor{};
        textureDescriptor.address = resourceHeaps[1]->getAllocation().getHostPtr();
        textureDescriptor.size    = static_cast<size_t>(heapProperties.imageDescriptorSize);
        VK_CHECK(vkd.writeResourceDescriptorsEXT(device, 1u, &textureDescriptorInfo, &textureDescriptor));

        VkSamplerCreateInfo samplerCreateInfo = initVulkanStructure();
        samplerCreateInfo.magFilter           = VK_FILTER_NEAREST;
        samplerCreateInfo.minFilter           = VK_FILTER_NEAREST;
        samplerCreateInfo.mipmapMode          = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerCreateInfo.addressModeU        = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerCreateInfo.addressModeV        = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerCreateInfo.addressModeW        = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerCreateInfo.maxAnisotropy       = 1.0f;
        samplerCreateInfo.compareOp           = VK_COMPARE_OP_NEVER;
        samplerCreateInfo.borderColor         = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;

        VkHostAddressRangeEXT samplerDescriptor{};
        samplerDescriptor.address = samplerHeaps[1]->getAllocation().getHostPtr();
        samplerDescriptor.size    = static_cast<size_t>(heapProperties.samplerDescriptorSize);
        VK_CHECK(vkd.writeSamplerDescriptorsEXT(device, 1u, &samplerCreateInfo, &samplerDescriptor));

        for (uint32_t i = 0; i < 2u; ++i)
        {
            flushAlloc(vkd, device, resourceHeaps[i]->getAllocation());
            flushAlloc(vkd, device, samplerHeaps[i]->getAllocation());
        }
    }

    PushData garbagePushData;
    std::memset(&garbagePushData, 0xff, sizeof(garbagePushData));
    garbagePushData.cond  = 0u;
    garbagePushData.count = 0u;
    garbagePushData.z     = (testType == GraphicsTestType::DEPTH_TEST_FAIL) ? 1.0f : 0.0f;
    garbagePushData.w     = (testType == GraphicsTestType::OUTSIDE_CLIP_VOLUME) ? -1.0f : 1.0f;

    PushData validPushData;
    std::memset(&validPushData, 0, sizeof(validPushData));
    validPushData.unifAddress = getBufferDeviceAddress(vkd, device, *unifBuffer);
    validPushData.cond        = 1u;
    validPushData.count       = geometryShader ? 3u : 1u;
    validPushData.z           = 0.0f;
    validPushData.w           = 1.0f;

    VkDescriptorSetAndBindingMappingEXT mappings[3];
    mappings[0]                                      = initVulkanStructure();
    mappings[0].descriptorSet                        = 0u;
    mappings[0].firstBinding                         = 1u;
    mappings[0].bindingCount                         = 1u;
    mappings[0].resourceMask                         = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    mappings[0].source                               = VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT;
    mappings[0].sourceData.pushAddressOffset         = static_cast<uint32_t>(sizeof(VkDeviceAddress));
    mappings[1]                                      = initVulkanStructure();
    mappings[1].descriptorSet                        = 0u;
    mappings[1].firstBinding                         = 3u;
    mappings[1].bindingCount                         = 1u;
    mappings[1].resourceMask                         = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    mappings[1].source                               = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_CONSTANT_OFFSET_EXT;
    mappings[1].sourceData.constantOffset.heapOffset = 0u;
    mappings[2]                                      = initVulkanStructure();
    mappings[2].descriptorSet                        = 0u;
    mappings[2].firstBinding                         = 4u;
    mappings[2].bindingCount                         = 1u;
    mappings[2].resourceMask                         = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    mappings[2].source                               = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_CONSTANT_OFFSET_EXT;
    mappings[2].sourceData.constantOffset.heapOffset = 0u;

    VkShaderDescriptorSetAndBindingMappingInfoEXT mappingInfo = initVulkanStructure();
    mappingInfo.mappingCount                                  = 3u;
    mappingInfo.pMappings                                     = mappings;

    const auto &binaries = m_context.getBinaryCollection();
    Move<VkShaderModule> vertModule;
    Move<VkShaderModule> geomModule;
    Move<VkShaderModule> taskModule;
    Move<VkShaderModule> meshModule;
    std::vector<VkPipelineShaderStageCreateInfo> stages;
    VkPipelineShaderStageCreateInfo stage = initVulkanStructure(&mappingInfo);
    stage.pName                           = "main";
    if (meshShader)
    {
        taskModule   = createShaderModule(vkd, device, binaries.get("task"));
        stage.stage  = VK_SHADER_STAGE_TASK_BIT_EXT;
        stage.module = *taskModule;
        stages.push_back(stage);

        meshModule   = createShaderModule(vkd, device, binaries.get("mesh"));
        stage.stage  = VK_SHADER_STAGE_MESH_BIT_EXT;
        stage.module = *meshModule;
        stages.push_back(stage);
    }
    else
    {
        vertModule   = createShaderModule(vkd, device, binaries.get("vert"));
        stage.stage  = VK_SHADER_STAGE_VERTEX_BIT;
        stage.module = *vertModule;
        stages.push_back(stage);
    }
    if (geometryShader)
    {
        geomModule   = createShaderModule(vkd, device, binaries.get("geom"));
        stage.stage  = VK_SHADER_STAGE_GEOMETRY_BIT;
        stage.module = *geomModule;
        stages.push_back(stage);
    }
    const auto fragModule = createShaderModule(vkd, device, binaries.get("frag"));
    stage.stage           = VK_SHADER_STAGE_FRAGMENT_BIT;
    stage.module          = *fragModule;
    stages.push_back(stage);

    VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    VkPipelineInputAssemblyStateCreateInfo inputAssemblyState = initVulkanStructure();
    inputAssemblyState.topology                               = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    const VkViewport viewport = makeViewport(size, size);
    const VkRect2D scissor    = makeRect2D(size, size);

    VkPipelineViewportStateCreateInfo viewportState = initVulkanStructure();
    viewportState.viewportCount                     = 1u;
    viewportState.pViewports                        = &viewport;
    viewportState.scissorCount                      = 1u;
    viewportState.pScissors                         = &scissor;

    VkPipelineRasterizationStateCreateInfo rasterizationState = initVulkanStructure();
    rasterizationState.polygonMode                            = VK_POLYGON_MODE_FILL;
    rasterizationState.cullMode                               = VK_CULL_MODE_NONE;
    rasterizationState.frontFace                              = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizationState.lineWidth                              = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisampleState = initVulkanStructure();
    multisampleState.rasterizationSamples                 = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencilState = initVulkanStructure();
    depthStencilState.depthTestEnable                       = VK_TRUE;
    depthStencilState.depthCompareOp                        = VK_COMPARE_OP_LESS;
    depthStencilState.stencilTestEnable = (testType == GraphicsTestType::STENCIL_TEST_FAIL) ? VK_TRUE : VK_FALSE;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo colorBlendState = initVulkanStructure();
    colorBlendState.attachmentCount                     = 1u;
    colorBlendState.pAttachments                        = &colorBlendAttachment;

    std::vector<VkDynamicState> dynamicStates = {VK_DYNAMIC_STATE_SCISSOR};
    if (testType == GraphicsTestType::STENCIL_TEST_FAIL)
        dynamicStates.push_back(VK_DYNAMIC_STATE_STENCIL_OP);
    else if (testType == GraphicsTestType::SAMPLE_MASK_ZERO)
        dynamicStates.push_back(VK_DYNAMIC_STATE_SAMPLE_MASK_EXT);
    else if (testType == GraphicsTestType::CULL_FRONT_AND_BACK)
        dynamicStates.push_back(VK_DYNAMIC_STATE_CULL_MODE);
    else if (testType == GraphicsTestType::RASTERIZER_DISCARD)
        dynamicStates.push_back(VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE);

    VkPipelineDynamicStateCreateInfo dynamicState = initVulkanStructure();
    dynamicState.dynamicStateCount                = de::sizeU32(dynamicStates);
    dynamicState.pDynamicStates                   = de::dataOrNull(dynamicStates);

    VkPipelineRenderingCreateInfo renderingCreateInfo = initVulkanStructure();
    renderingCreateInfo.colorAttachmentCount          = 1u;
    renderingCreateInfo.pColorAttachmentFormats       = &colorFormat;
    renderingCreateInfo.depthAttachmentFormat         = dsFormat;
    renderingCreateInfo.stencilAttachmentFormat       = dsFormat;

    VkPipelineCreateFlags2CreateInfoKHR pipelineFlags = initVulkanStructure(&renderingCreateInfo);
    pipelineFlags.flags                               = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT;

    VkGraphicsPipelineCreateInfo pipelineCreateInfo = initVulkanStructure(&pipelineFlags);
    pipelineCreateInfo.stageCount                   = de::sizeU32(stages);
    pipelineCreateInfo.pStages                      = de::dataOrNull(stages);
    if (!meshShader)
    {
        pipelineCreateInfo.pVertexInputState   = &vertexInputState;
        pipelineCreateInfo.pInputAssemblyState = &inputAssemblyState;
    }
    pipelineCreateInfo.pViewportState      = &viewportState;
    pipelineCreateInfo.pRasterizationState = &rasterizationState;
    pipelineCreateInfo.pMultisampleState   = &multisampleState;
    pipelineCreateInfo.pDepthStencilState  = &depthStencilState;
    pipelineCreateInfo.pColorBlendState    = &colorBlendState;
    pipelineCreateInfo.pDynamicState       = &dynamicState;
    const auto pipeline                    = createGraphicsPipeline(vkd, device, VK_NULL_HANDLE, &pipelineCreateInfo);

    VkPushDataInfoEXT garbagePushDataInfo = initVulkanStructure();
    garbagePushDataInfo.offset            = 0u;
    garbagePushDataInfo.data.address      = &garbagePushData;
    garbagePushDataInfo.data.size         = sizeof(garbagePushData);

    VkPushDataInfoEXT validPushDataInfo = initVulkanStructure();
    validPushDataInfo.offset            = 0u;
    validPushDataInfo.data.address      = &validPushData;
    validPushDataInfo.data.size         = sizeof(validPushData);

    VkRect2D garbageScissor = makeRect2D(size, size);
    if (testType == GraphicsTestType::SCISSOR_ZERO_EXTENT)
        garbageScissor = makeRect2D(0, 0, 0u, 0u);
    else if (testType == GraphicsTestType::SCISSOR_OUTSIDE_ATTACHMENT)
        garbageScissor = makeRect2D(static_cast<int32_t>(size), static_cast<int32_t>(size), 1u, 1u);
    const VkRect2D validScissor = makeRect2D(static_cast<int32_t>(size / 2u), 0, size / 2u, size);

    const auto cmdPool   = makeCommandPool(vkd, device, queueIndex);
    const auto cmdBuffer = allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vkd, *cmdBuffer);
    if (texture)
    {
        const auto clearBarrier =
            makeImageMemoryBarrier(0u, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, **textureImage, textureRange);
        cmdPipelineImageMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                      VK_PIPELINE_STAGE_TRANSFER_BIT, &clearBarrier);

        VkClearColorValue textureColor{};
        textureColor.float32[0] = 1.0f;
        vkd.cmdClearColorImage(*cmdBuffer, **textureImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &textureColor, 1u,
                               &textureRange);

        const auto sampleBarrier = makeImageMemoryBarrier(
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, **textureImage, textureRange);
        cmdPipelineImageMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, &sampleBarrier);
    }
    const VkImageMemoryBarrier attachmentBarriers[] = {
        makeImageMemoryBarrier(0u, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, *colorImage, colorRange),
        makeImageMemoryBarrier(
            0u, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, *dsImage, dsRange),
    };
    cmdPipelineImageMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                      VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                  attachmentBarriers, 2u);
    beginRendering(vkd, *cmdBuffer, *colorView, *dsView, true, makeRect2D(size, size),
                   makeClearValueColorU32(defaultValue, 0u, 0u, 0u), makeClearValueDepthStencil(0.5f, 0u),
                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                   VK_ATTACHMENT_LOAD_OP_CLEAR);
    vkd.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);
    vkd.cmdBindIndexBuffer(*cmdBuffer, *indexBuffer, 0u, VK_INDEX_TYPE_UINT32);

    vkd.cmdSetScissor(*cmdBuffer, 0u, 1u, &garbageScissor);
    if (testType == GraphicsTestType::STENCIL_TEST_FAIL)
    {
        vkd.cmdSetStencilOp(*cmdBuffer, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
                            VK_STENCIL_OP_KEEP, VK_COMPARE_OP_NEVER);
    }
    else if (testType == GraphicsTestType::SAMPLE_MASK_ZERO)
    {
        const VkSampleMask sampleMask = 0u;
        vkd.cmdSetSampleMaskEXT(*cmdBuffer, VK_SAMPLE_COUNT_1_BIT, &sampleMask);
    }
    else if (testType == GraphicsTestType::CULL_FRONT_AND_BACK)
    {
        vkd.cmdSetCullMode(*cmdBuffer, VK_CULL_MODE_FRONT_AND_BACK);
    }
    else if (testType == GraphicsTestType::RASTERIZER_DISCARD)
    {
        vkd.cmdSetRasterizerDiscardEnable(*cmdBuffer, VK_TRUE);
    }
    if (texture)
    {
        vkd.cmdBindResourceHeapEXT(*cmdBuffer, &resourceHeapInfos[0]);
        vkd.cmdBindSamplerHeapEXT(*cmdBuffer, &samplerHeapInfos[0]);
    }

    vkd.cmdPushDataEXT(*cmdBuffer, &garbagePushDataInfo);

    if (testType == GraphicsTestType::DEGENERATE_TRIANGLE)
        vkd.cmdDrawIndexed(*cmdBuffer, 3u, 1u, 0u, 0, 0u);
    else if (testType == GraphicsTestType::DRAW_ZERO_VERTICES)
        vkd.cmdDraw(*cmdBuffer, 0u, 1u, 0u, 0u);
    else if (testType == GraphicsTestType::DRAW_ZERO_INSTANCES)
        vkd.cmdDraw(*cmdBuffer, 3u, 0u, 0u, 0u);
    else if (testType == GraphicsTestType::DRAW_INDIRECT_ZERO)
        vkd.cmdDrawIndirect(*cmdBuffer, *indirectBuffer, 0u, 1u, static_cast<uint32_t>(sizeof(VkDrawIndirectCommand)));
    else if (testType == GraphicsTestType::DRAW_INDIRECT_COUNT_ZERO)
        vkd.cmdDrawIndirectCount(*cmdBuffer, *indirectBuffer, 0u, *indirectBuffer, countOffset, 1u,
                                 static_cast<uint32_t>(sizeof(VkDrawIndirectCommand)));
    else if (testType == GraphicsTestType::DRAW_INDEXED_INDIRECT_ZERO)
        vkd.cmdDrawIndexedIndirect(*cmdBuffer, *indirectBuffer, 0u, 1u,
                                   static_cast<uint32_t>(sizeof(VkDrawIndexedIndirectCommand)));
    else if (meshShader)
        vkd.cmdDrawMeshTasksEXT(*cmdBuffer, 1u, 1u, 1u);
    else
        vkd.cmdDraw(*cmdBuffer, 3u, 1u, 0u, 0u);

    vkd.cmdSetScissor(*cmdBuffer, 0u, 1u, &validScissor);
    if (testType == GraphicsTestType::STENCIL_TEST_FAIL)
        vkd.cmdSetStencilOp(*cmdBuffer, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
                            VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS);
    else if (testType == GraphicsTestType::SAMPLE_MASK_ZERO)
    {
        const VkSampleMask sampleMask = ~0u;
        vkd.cmdSetSampleMaskEXT(*cmdBuffer, VK_SAMPLE_COUNT_1_BIT, &sampleMask);
    }
    else if (testType == GraphicsTestType::CULL_FRONT_AND_BACK)
        vkd.cmdSetCullMode(*cmdBuffer, VK_CULL_MODE_NONE);
    else if (testType == GraphicsTestType::RASTERIZER_DISCARD)
        vkd.cmdSetRasterizerDiscardEnable(*cmdBuffer, VK_FALSE);
    if (texture)
    {
        vkd.cmdBindResourceHeapEXT(*cmdBuffer, &resourceHeapInfos[1]);
        vkd.cmdBindSamplerHeapEXT(*cmdBuffer, &samplerHeapInfos[1]);
    }
    vkd.cmdPushDataEXT(*cmdBuffer, &validPushDataInfo);
    if (meshShader)
        vkd.cmdDrawMeshTasksEXT(*cmdBuffer, 1u, 1u, 1u);
    else
        vkd.cmdDraw(*cmdBuffer, 3u, 1u, 0u, 0u);
    endRendering(vkd, *cmdBuffer);
    copyImageToBuffer(vkd, *cmdBuffer, *colorImage, *resultBuffer, tcu::IVec2(size, size));
    endCommandBuffer(vkd, *cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, *cmdBuffer);

    invalidateAlloc(vkd, device, resultBuffer.getAllocation());

    const uint32_t *pixels = static_cast<const uint32_t *>(resultBuffer.getAllocation().getHostPtr());

    bool fail = false;
    for (uint32_t y = 0; y < size; ++y)
    {
        for (uint32_t x = 0; x < size; ++x)
        {
            const uint32_t expected = (x < size / 2u) ? defaultValue : expectedValue;
            if (pixels[y * size + x] != expected)
            {
                log << tcu::TestLog::Message << "Pixel (" << x << ", " << y << ") expected " << expected << ", but was "
                    << pixels[y * size + x] << tcu::TestLog::EndMessage;
                fail = true;
            }
        }
    }

    if (fail)
        return tcu::TestStatus::fail("Fail");

    return tcu::TestStatus::pass("Pass");
}

class GraphicsTestCase : public vkt::TestCase
{
public:
    GraphicsTestCase(tcu::TestContext &testCtx, const std::string &name, const GraphicsTestParams &params)
        : vkt::TestCase(testCtx, name)
        , m_params(params)
    {
    }
    virtual ~GraphicsTestCase() = default;

    void initPrograms(SourceCollections &programCollection) const override;
    void checkSupport(Context &context) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new GraphicsTestInstance(context, m_params);
    }

private:
    const GraphicsTestParams m_params;
};

void GraphicsTestCase::initPrograms(SourceCollections &programCollection) const
{
    const GraphicsTestType testType = m_params.testType;
    const bool texture              = m_params.resourceType == ResourceType::TEXTURE;
    const bool meshShader           = testType == GraphicsTestType::TASK_EMITS_NO_MESH_TASKS;
    const bool terminate            = testType == GraphicsTestType::TERMINATE_INVOCATION;
    const bool earlyFragmentTests =
        testType == GraphicsTestType::DEPTH_TEST_FAIL || testType == GraphicsTestType::STENCIL_TEST_FAIL || terminate;
    const bool preRasterReadsG = isZeroCountDraw(testType) || meshShader;
    const ShaderBuildOptions buildOptions(programCollection.usedVulkanVersion, SPIRV_VERSION_1_4, 0u, true);

    if (meshShader)
    {
        programCollection.glslSources.add("task") << glu::TaskSource(R"(#version 460
#extension GL_EXT_mesh_shader : require
layout(local_size_x = 1) in;
layout(push_constant) uniform PC {
    layout(offset = 20) uint count;
} pc;

void main() {
    EmitMeshTasksEXT(pc.count, pc.count, pc.count);
}
)") << buildOptions;

        programCollection.glslSources.add("mesh") << glu::MeshSource(R"(#version 460
#extension GL_EXT_mesh_shader : require
layout(local_size_x = 1) in;
layout(triangles, max_vertices = 3, max_primitives = 1) out;
layout(set = 0, binding = 1) readonly uniform G {
    uvec4 v[16];
} g;
layout(push_constant) uniform PC {
    layout(offset = 28) float z;
} pc;
layout(location = 0) out vec2 uv[];
layout(location = 1) flat out uint vg[];

void main() {
    SetMeshOutputsEXT(3, 1);
    for (uint i = 0u; i < 3u; ++i) {
        vec2 p = vec2((i << 1) & 2u, i & 2u);
        gl_MeshVerticesEXT[i].gl_Position = vec4(p * 2.0 - 1.0, pc.z, 1.0);
        uv[i] = p;
        vg[i] = g.v[1].x;
    }
    gl_PrimitiveTriangleIndicesEXT[0] = uvec3(0, 1, 2);
}
)") << buildOptions;
    }
    else if (testType == GraphicsTestType::OUTSIDE_CLIP_VOLUME)
    {
        programCollection.glslSources.add("vert") << glu::VertexSource(R"(#version 460
layout(push_constant) uniform PC {
    layout(offset = 28) float z;
    float w;
} pc;
layout(location = 0) out vec2 uv;

void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, pc.z, pc.w);
    uv = p;
}
)");
    }
    else if (isZeroCountDraw(testType))
    {
        programCollection.glslSources.add("vert") << glu::VertexSource(R"(#version 460
layout(set = 0, binding = 1) readonly uniform G {
    uvec4 v[16];
} g;
layout(push_constant) uniform PC {
    layout(offset = 28) float z;
} pc;
layout(location = 0) out vec2 uv;
layout(location = 1) flat out uint vg;

void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, pc.z, 1.0);
    uv = p;
    vg = g.v[1].x;
}
)");
    }
    else
    {
        programCollection.glslSources.add("vert") << glu::VertexSource(R"(#version 460
layout(push_constant) uniform PC {
    layout(offset = 28) float z;
} pc;
layout(location = 0) out vec2 uv;

void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, pc.z, 1.0);
    uv = p;
}
)");
    }

    if (testType == GraphicsTestType::GEOMETRY_EMITS_NO_PRIMITIVES)
    {
        programCollection.glslSources.add("geom") << glu::GeometrySource(R"(#version 460
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(push_constant) uniform PC {
    layout(offset = 20) uint count;
} pc;
layout(location = 0) in vec2 inUv[];
layout(location = 0) out vec2 uv;

void main() {
    for (uint i = 0u; i < pc.count; ++i) {
        gl_Position = gl_in[i].gl_Position;
        uv = inUv[i];
        EmitVertex();
    }
}
)");
    }

    std::string frag = "#version 460\n";
    if (terminate)
        frag += "#extension GL_EXT_terminate_invocation : require\n";
    if (earlyFragmentTests)
        frag += "layout(early_fragment_tests) in;\n";
    if (texture)
    {
        frag += R"(layout(set = 0, binding = 3) uniform texture2D tex;
layout(set = 0, binding = 4) uniform sampler smp;
layout(location = 0) in vec2 uv;
)";
    }
    else
    {
        frag += R"(layout(set = 0, binding = 1) readonly uniform G {
    uvec4 v[16];
} g;
)";
    }
    if (preRasterReadsG)
        frag += "layout(location = 1) flat in uint vg;\n";
    if (terminate)
    {
        frag += R"(layout(push_constant) uniform PC {
    layout(offset = 16) uint cond;
} pc;
)";
    }
    frag += R"(layout(location = 0) out uint color;

void main() {
)";
    if (terminate)
    {
        frag += R"(    if (pc.cond == 0) {
        terminateInvocation;
    }
)";
    }
    frag += texture ? "    color = floatBitsToUint(texture(sampler2D(tex, smp), uv).x)" : "    color = g.v[0].x";
    frag += preRasterReadsG ? " + vg;\n}\n" : ";\n}\n";

    if (meshShader)
        programCollection.glslSources.add("frag") << glu::FragmentSource(frag) << buildOptions;
    else
        programCollection.glslSources.add("frag") << glu::FragmentSource(frag);
}

void GraphicsTestCase::checkSupport(Context &context) const
{
    context.requireDeviceFunctionality("VK_EXT_descriptor_heap");
    context.requireDeviceFunctionality("VK_KHR_dynamic_rendering");

    const GraphicsTestType testType = m_params.testType;
    if (testType == GraphicsTestType::STENCIL_TEST_FAIL || testType == GraphicsTestType::CULL_FRONT_AND_BACK)
        context.requireDeviceFunctionality("VK_EXT_extended_dynamic_state");
    else if (testType == GraphicsTestType::SAMPLE_MASK_ZERO)
    {
        context.requireDeviceFunctionality("VK_EXT_extended_dynamic_state3");
        if (!context.getExtendedDynamicState3FeaturesEXT().extendedDynamicState3SampleMask)
            TCU_THROW(NotSupportedError, "extendedDynamicState3SampleMask is not supported");
    }
    else if (testType == GraphicsTestType::RASTERIZER_DISCARD)
        context.requireDeviceFunctionality("VK_EXT_extended_dynamic_state2");
    else if (testType == GraphicsTestType::DRAW_INDIRECT_COUNT_ZERO)
        context.requireDeviceFunctionality("VK_KHR_draw_indirect_count");
    else if (testType == GraphicsTestType::TERMINATE_INVOCATION)
        context.requireDeviceFunctionality("VK_KHR_shader_terminate_invocation");
    else if (testType == GraphicsTestType::TASK_EMITS_NO_MESH_TASKS)
    {
        context.requireDeviceFunctionality("VK_EXT_mesh_shader");
        if (!context.getMeshShaderFeaturesEXT().meshShader || !context.getMeshShaderFeaturesEXT().taskShader)
            TCU_THROW(NotSupportedError, "meshShader and taskShader are not supported");
    }
    else if (testType == GraphicsTestType::GEOMETRY_EMITS_NO_PRIMITIVES)
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_GEOMETRY_SHADER);
}

class MappingTestInstance : public vkt::TestInstance
{
public:
    MappingTestInstance(Context &context, const MappingTestParams &params)
        : vkt::TestInstance(context)
        , m_params(params)
    {
    }
    virtual ~MappingTestInstance() = default;

    tcu::TestStatus iterate() override;

private:
    void createResources();
    void executeCompute(PushData garbagePushData, PushData validPushData, std::vector<uint32_t> &garbageResults,
                        std::vector<uint32_t> &validResults) const;
    void executeGraphics(const PushData &garbagePushData, const PushData &validPushData,
                         std::vector<uint32_t> &garbageResults, std::vector<uint32_t> &validResults) const;

    const MappingTestParams m_params;
    de::MovePtr<BufferWithMemory> m_dataBuffer;
    de::MovePtr<ImageWithMemory> m_image;
    de::MovePtr<BufferWithMemory> m_indirectBuffers[2];
    de::MovePtr<BufferWithMemory> m_resourceHeap;
    de::MovePtr<BufferWithMemory> m_samplerHeap;
    VkBindHeapInfoEXT m_resourceHeapInfo;
    VkBindHeapInfoEXT m_samplerHeapInfo;
    VkDescriptorSetAndBindingMappingEXT m_mapping;
};

void MappingTestInstance::createResources()
{
    const auto &vkd               = m_context.getDeviceInterface();
    const auto device             = m_context.getDevice();
    auto &allocator               = m_context.getDefaultAllocator();
    const auto &heapProperties    = m_context.getDescriptorHeapPropertiesEXT();
    const MappingType mappingType = m_params.mappingType;
    const bool storageImage       = mappingType == MappingType::HEAP_STORAGE_IMAGE;
    const bool image              = m_params.isTexture() || storageImage;

    const uint32_t goodValue        = 0x600DF00Du;
    const uint32_t addressOffset    = 8u;
    const VkDeviceSize dataSize     = 16u * sizeof(tcu::UVec4);
    const VkDeviceSize indirectSize = 64u;
    const VkDeviceSize bufferStride =
        alignUp(heapProperties.bufferDescriptorSize, heapProperties.bufferDescriptorAlignment);
    const VkDeviceSize imageStride =
        alignUp(heapProperties.imageDescriptorSize, heapProperties.imageDescriptorAlignment);
    const VkDeviceSize samplerStride =
        alignUp(heapProperties.samplerDescriptorSize, heapProperties.samplerDescriptorAlignment);

    std::vector<uint32_t> data(static_cast<size_t>(dataSize / sizeof(uint32_t)), 0u);
    data[0] = goodValue;

    VkDeviceAddressRangeEXT dataRange          = {};
    VkImageViewCreateInfo viewCreateInfo       = initVulkanStructure();
    VkImageDescriptorInfoEXT imageInfo         = initVulkanStructure();
    VkResourceDescriptorInfoEXT descriptorInfo = initVulkanStructure();
    if (image)
    {
        const VkFormat format      = storageImage ? VK_FORMAT_R32_UINT : VK_FORMAT_R32_SFLOAT;
        const VkImageLayout layout = storageImage ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkImageCreateInfo imageCreateInfo = initVulkanStructure();
        imageCreateInfo.imageType         = VK_IMAGE_TYPE_2D;
        imageCreateInfo.format            = format;
        imageCreateInfo.extent            = makeExtent3D(1u, 1u, 1u);
        imageCreateInfo.mipLevels         = 1u;
        imageCreateInfo.arrayLayers       = 1u;
        imageCreateInfo.samples           = VK_SAMPLE_COUNT_1_BIT;
        imageCreateInfo.tiling            = VK_IMAGE_TILING_OPTIMAL;
        imageCreateInfo.usage =
            (storageImage ? VK_IMAGE_USAGE_STORAGE_BIT : VK_IMAGE_USAGE_SAMPLED_BIT) | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        imageCreateInfo.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
        imageCreateInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        m_image                       = de::MovePtr<ImageWithMemory>(
            new ImageWithMemory(vkd, device, allocator, imageCreateInfo, MemoryRequirement::Any));

        viewCreateInfo.image            = **m_image;
        viewCreateInfo.viewType         = VK_IMAGE_VIEW_TYPE_2D;
        viewCreateInfo.format           = format;
        viewCreateInfo.components       = makeComponentMappingIdentity();
        viewCreateInfo.subresourceRange = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);

        imageInfo.pView  = &viewCreateInfo;
        imageInfo.layout = layout;

        descriptorInfo.type        = storageImage ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        descriptorInfo.data.pImage = &imageInfo;

        VkClearColorValue clearValue{};
        if (storageImage)
            clearValue.uint32[0] = goodValue;
        else
            clearValue.float32[0] = 1.0f;
        clearColorImage(vkd, device, m_context.getUniversalQueue(), m_context.getUniversalQueueFamilyIndex(), **m_image,
                        clearValue, VK_IMAGE_LAYOUT_UNDEFINED, layout, VK_ACCESS_SHADER_READ_BIT,
                        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    }
    else if (mappingType != MappingType::RESOURCE_HEAP_DATA)
    {
        m_dataBuffer = de::MovePtr<BufferWithMemory>(new BufferWithMemory(
            vkd, device, allocator,
            makeBufferCreateInfo(dataSize, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                               VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
            MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress));
        std::memcpy(m_dataBuffer->getAllocation().getHostPtr(), data.data(), static_cast<size_t>(dataSize));
        flushAlloc(vkd, device, m_dataBuffer->getAllocation());

        dataRange.address = getBufferDeviceAddress(vkd, device, m_dataBuffer->get());
        dataRange.size    = dataSize;

        descriptorInfo.type = (mappingType == MappingType::HEAP_SSBO) ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER :
                                                                        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        descriptorInfo.data.pAddressRange = &dataRange;
    }

    if (m_params.isIndirect())
    {
        for (uint32_t i = 0; i < 2u; ++i)
        {
            m_indirectBuffers[i] = de::MovePtr<BufferWithMemory>(
                new BufferWithMemory(vkd, device, allocator,
                                     makeBufferCreateInfo(indirectSize, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                                                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
                                     MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress));
            std::memset(m_indirectBuffers[i]->getAllocation().getHostPtr(), 0, static_cast<size_t>(indirectSize));
        }

        uint8_t *garbageData =
            static_cast<uint8_t *>(m_indirectBuffers[0]->getAllocation().getHostPtr()) + addressOffset;
        uint8_t *validData = static_cast<uint8_t *>(m_indirectBuffers[1]->getAllocation().getHostPtr()) + addressOffset;
        if (mappingType == MappingType::INDIRECT_ADDRESS)
        {
            std::memset(garbageData, 0xff, sizeof(VkDeviceAddress));
            std::memcpy(validData, &dataRange.address, sizeof(VkDeviceAddress));
        }
        else if (mappingType == MappingType::HEAP_WITH_INDIRECT_INDEX)
        {
            const uint32_t garbageIndex = 0u;
            const uint32_t validIndex   = 1u;
            std::memcpy(garbageData, &garbageIndex, sizeof(garbageIndex));
            std::memcpy(validData, &validIndex, sizeof(validIndex));
        }
        else
        {
            std::vector<uint32_t> garbageIndices(8u, 0xFFFFFFFFu);
            std::vector<uint32_t> validIndices(8u, 1u);
            garbageIndices[0] = 1u;
            std::memcpy(garbageData, garbageIndices.data(), 8u * sizeof(uint32_t));
            std::memcpy(validData, validIndices.data(), 8u * sizeof(uint32_t));
        }

        for (uint32_t i = 0; i < 2u; ++i)
            flushAlloc(vkd, device, m_indirectBuffers[i]->getAllocation());
    }

    if (mappingType != MappingType::INDIRECT_ADDRESS)
    {
        const VkDeviceSize descriptorStride = image ? imageStride : bufferStride;
        const VkDeviceSize descriptorSize =
            image ? heapProperties.imageDescriptorSize : heapProperties.bufferDescriptorSize;
        const VkDeviceSize userSize =
            alignUp((mappingType == MappingType::RESOURCE_HEAP_DATA) ? dataSize : 2u * descriptorStride,
                    heapProperties.resourceHeapAlignment);
        m_resourceHeap = createHeap(vkd, device, allocator, userSize, heapProperties.minResourceHeapReservedRange,
                                    m_resourceHeapInfo);

        uint8_t *heapData = static_cast<uint8_t *>(m_resourceHeap->getAllocation().getHostPtr());
        if (mappingType == MappingType::RESOURCE_HEAP_DATA)
            std::memcpy(heapData, data.data(), static_cast<size_t>(dataSize));
        else
        {
            const uint32_t validSlot = (mappingType == MappingType::HEAP_SAMPLER) ? 0u : 1u;
            if (mappingType != MappingType::HEAP_SAMPLER)
                std::memset(heapData, 0xff, static_cast<size_t>(descriptorSize));

            VkHostAddressRangeEXT descriptor{};
            descriptor.address = heapData + validSlot * descriptorStride;
            descriptor.size    = static_cast<size_t>(descriptorSize);
            VK_CHECK(vkd.writeResourceDescriptorsEXT(device, 1u, &descriptorInfo, &descriptor));
        }
        flushAlloc(vkd, device, m_resourceHeap->getAllocation());
    }

    if (m_params.isTexture())
    {
        const VkDeviceSize userSize = alignUp(2u * samplerStride, heapProperties.samplerHeapAlignment);
        m_samplerHeap =
            createHeap(vkd, device, allocator, userSize, heapProperties.minSamplerHeapReservedRange, m_samplerHeapInfo);

        VkSamplerCreateInfo samplerCreateInfo = initVulkanStructure();
        samplerCreateInfo.magFilter           = VK_FILTER_NEAREST;
        samplerCreateInfo.minFilter           = VK_FILTER_NEAREST;
        samplerCreateInfo.mipmapMode          = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerCreateInfo.addressModeU        = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerCreateInfo.addressModeV        = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerCreateInfo.addressModeW        = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerCreateInfo.maxAnisotropy       = 1.0f;
        samplerCreateInfo.compareOp           = VK_COMPARE_OP_NEVER;
        samplerCreateInfo.borderColor         = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;

        uint8_t *heapData        = static_cast<uint8_t *>(m_samplerHeap->getAllocation().getHostPtr());
        const uint32_t validSlot = (mappingType == MappingType::HEAP_SAMPLER) ? 1u : 0u;
        if (mappingType == MappingType::HEAP_SAMPLER)
            std::memset(heapData, 0xff, static_cast<size_t>(heapProperties.samplerDescriptorSize));

        VkHostAddressRangeEXT descriptor{};
        descriptor.address = heapData + validSlot * samplerStride;
        descriptor.size    = static_cast<size_t>(heapProperties.samplerDescriptorSize);
        VK_CHECK(vkd.writeSamplerDescriptorsEXT(device, 1u, &samplerCreateInfo, &descriptor));
        flushAlloc(vkd, device, m_samplerHeap->getAllocation());
    }

    m_mapping               = initVulkanStructure();
    m_mapping.descriptorSet = 0u;
    m_mapping.firstBinding  = 1u;
    m_mapping.bindingCount  = (mappingType == MappingType::HEAP_WITH_INDIRECT_INDEX_ARRAY) ? 8u : 1u;
    m_mapping.resourceMask  = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    if (mappingType == MappingType::INDIRECT_ADDRESS)
    {
        m_mapping.source                                   = VK_DESCRIPTOR_MAPPING_SOURCE_INDIRECT_ADDRESS_EXT;
        m_mapping.sourceData.indirectAddress.pushOffset    = static_cast<uint32_t>(offsetof(PushData, unifAddress));
        m_mapping.sourceData.indirectAddress.addressOffset = addressOffset;
    }
    else if (mappingType == MappingType::HEAP_WITH_PUSH_INDEX)
    {
        m_mapping.source                               = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_PUSH_INDEX_EXT;
        m_mapping.sourceData.pushIndex.pushOffset      = static_cast<uint32_t>(offsetof(PushData, index));
        m_mapping.sourceData.pushIndex.heapIndexStride = static_cast<uint32_t>(bufferStride);
    }
    else if (mappingType == MappingType::HEAP_WITH_INDIRECT_INDEX)
    {
        m_mapping.source                                   = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_INDIRECT_INDEX_EXT;
        m_mapping.sourceData.indirectIndex.pushOffset      = static_cast<uint32_t>(offsetof(PushData, unifAddress));
        m_mapping.sourceData.indirectIndex.addressOffset   = addressOffset;
        m_mapping.sourceData.indirectIndex.heapIndexStride = static_cast<uint32_t>(bufferStride);
    }
    else if (mappingType == MappingType::HEAP_WITH_INDIRECT_INDEX_ARRAY)
    {
        m_mapping.source = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_INDIRECT_INDEX_ARRAY_EXT;
        m_mapping.sourceData.indirectIndexArray.pushOffset    = static_cast<uint32_t>(offsetof(PushData, unifAddress));
        m_mapping.sourceData.indirectIndexArray.addressOffset = addressOffset;
        m_mapping.sourceData.indirectIndexArray.heapIndexStride = static_cast<uint32_t>(bufferStride);
    }
    else if (mappingType == MappingType::RESOURCE_HEAP_DATA)
    {
        m_mapping.source                         = VK_DESCRIPTOR_MAPPING_SOURCE_RESOURCE_HEAP_DATA_EXT;
        m_mapping.sourceData.heapData.pushOffset = static_cast<uint32_t>(offsetof(PushData, index));
    }
}

void MappingTestInstance::executeCompute(PushData garbagePushData, PushData validPushData,
                                         std::vector<uint32_t> &garbageResults,
                                         std::vector<uint32_t> &validResults) const
{
    const auto &vkd       = m_context.getDeviceInterface();
    const auto device     = m_context.getDevice();
    auto &allocator       = m_context.getDefaultAllocator();
    const auto queue      = m_context.getUniversalQueue();
    const auto queueIndex = m_context.getUniversalQueueFamilyIndex();

    const uint32_t invocationCount = 64u;
    const VkDeviceSize resultSize  = invocationCount * sizeof(uint32_t);

    BufferWithMemory resultBuffer(vkd, device, allocator,
                                  makeBufferCreateInfo(2u * resultSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT),
                                  MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    std::memset(resultBuffer.getAllocation().getHostPtr(), 0, static_cast<size_t>(2u * resultSize));
    flushAlloc(vkd, device, resultBuffer.getAllocation());

    const VkDeviceAddress resultAddress = getBufferDeviceAddress(vkd, device, *resultBuffer);
    garbagePushData.resultAddress       = resultAddress;
    validPushData.resultAddress         = resultAddress + resultSize;

    VkDescriptorSetAndBindingMappingEXT mappings[2];
    mappings[0]                              = initVulkanStructure();
    mappings[0].descriptorSet                = 0u;
    mappings[0].firstBinding                 = 0u;
    mappings[0].bindingCount                 = 1u;
    mappings[0].resourceMask                 = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    mappings[0].source                       = VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT;
    mappings[0].sourceData.pushAddressOffset = 0u;
    mappings[1]                              = m_mapping;

    VkShaderDescriptorSetAndBindingMappingInfoEXT mappingInfo = initVulkanStructure();
    mappingInfo.mappingCount                                  = m_params.isDirectHeapAccess() ? 1u : 2u;
    mappingInfo.pMappings                                     = mappings;

    VkPipelineCreateFlags2CreateInfoKHR pipelineFlags = initVulkanStructure();
    pipelineFlags.flags                               = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT;

    const auto shaderModule = createShaderModule(vkd, device, m_context.getBinaryCollection().get("comp"));

    VkComputePipelineCreateInfo pipelineCreateInfo = initVulkanStructure(&pipelineFlags);
    pipelineCreateInfo.stage                       = initVulkanStructure(&mappingInfo);
    pipelineCreateInfo.stage.stage                 = VK_SHADER_STAGE_COMPUTE_BIT;
    pipelineCreateInfo.stage.module                = *shaderModule;
    pipelineCreateInfo.stage.pName                 = "main";
    const auto pipeline = createComputePipeline(vkd, device, VK_NULL_HANDLE, &pipelineCreateInfo);

    VkPushDataInfoEXT garbagePushDataInfo = initVulkanStructure();
    garbagePushDataInfo.offset            = 0u;
    garbagePushDataInfo.data.address      = &garbagePushData;
    garbagePushDataInfo.data.size         = sizeof(garbagePushData);

    VkPushDataInfoEXT validPushDataInfo = initVulkanStructure();
    validPushDataInfo.offset            = 0u;
    validPushDataInfo.data.address      = &validPushData;
    validPushDataInfo.data.size         = sizeof(validPushData);

    const auto cmdPool   = makeCommandPool(vkd, device, queueIndex);
    const auto cmdBuffer = allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vkd, *cmdBuffer);
    vkd.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
    if (m_resourceHeap)
        vkd.cmdBindResourceHeapEXT(*cmdBuffer, &m_resourceHeapInfo);
    if (m_samplerHeap)
        vkd.cmdBindSamplerHeapEXT(*cmdBuffer, &m_samplerHeapInfo);
    vkd.cmdPushDataEXT(*cmdBuffer, &garbagePushDataInfo);
    vkd.cmdDispatch(*cmdBuffer, 1u, 1u, 1u);
    vkd.cmdPushDataEXT(*cmdBuffer, &validPushDataInfo);
    vkd.cmdDispatch(*cmdBuffer, 1u, 1u, 1u);
    const auto barrier = makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
    cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             &barrier);
    endCommandBuffer(vkd, *cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, *cmdBuffer);

    invalidateAlloc(vkd, device, resultBuffer.getAllocation());

    const uint32_t *results = static_cast<const uint32_t *>(resultBuffer.getAllocation().getHostPtr());
    garbageResults.resize(invocationCount);
    validResults.resize(invocationCount);
    std::memcpy(garbageResults.data(), results, static_cast<size_t>(resultSize));
    std::memcpy(validResults.data(), results + invocationCount, static_cast<size_t>(resultSize));
}

void MappingTestInstance::executeGraphics(const PushData &garbagePushData, const PushData &validPushData,
                                          std::vector<uint32_t> &garbageResults,
                                          std::vector<uint32_t> &validResults) const
{
    const auto &vki           = m_context.getInstanceInterface();
    const auto physicalDevice = m_context.getPhysicalDevice();
    const auto &vkd           = m_context.getDeviceInterface();
    const auto device         = m_context.getDevice();
    auto &allocator           = m_context.getDefaultAllocator();
    const auto queue          = m_context.getUniversalQueue();
    const auto queueIndex     = m_context.getUniversalQueueFamilyIndex();

    const uint32_t size         = 32u;
    const uint32_t defaultValue = 0xAu;

    const VkFormat colorFormat = VK_FORMAT_R32_UINT;
    const VkFormat dsFormat    = getDepthStencilFormat(vki, physicalDevice);

    VkImageCreateInfo imageCreateInfo = initVulkanStructure();
    imageCreateInfo.imageType         = VK_IMAGE_TYPE_2D;
    imageCreateInfo.format            = colorFormat;
    imageCreateInfo.extent            = makeExtent3D(size, size, 1u);
    imageCreateInfo.mipLevels         = 1u;
    imageCreateInfo.arrayLayers       = 1u;
    imageCreateInfo.samples           = VK_SAMPLE_COUNT_1_BIT;
    imageCreateInfo.tiling            = VK_IMAGE_TILING_OPTIMAL;
    imageCreateInfo.usage             = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    imageCreateInfo.sharingMode       = VK_SHARING_MODE_EXCLUSIVE;
    imageCreateInfo.initialLayout     = VK_IMAGE_LAYOUT_UNDEFINED;
    ImageWithMemory colorImage(vkd, device, allocator, imageCreateInfo, MemoryRequirement::Any);

    imageCreateInfo.format = dsFormat;
    imageCreateInfo.usage  = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    ImageWithMemory dsImage(vkd, device, allocator, imageCreateInfo, MemoryRequirement::Any);

    const VkImageSubresourceRange colorRange = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const VkImageSubresourceRange dsRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u, 0u, 1u);
    const auto colorView = makeImageView(vkd, device, *colorImage, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorRange);
    const auto dsView    = makeImageView(vkd, device, *dsImage, VK_IMAGE_VIEW_TYPE_2D, dsFormat, dsRange);

    BufferWithMemory resultBuffer(
        vkd, device, allocator, makeBufferCreateInfo(size * size * sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        MemoryRequirement::HostVisible);

    VkShaderDescriptorSetAndBindingMappingInfoEXT mappingInfo = initVulkanStructure();
    mappingInfo.mappingCount                                  = 1u;
    mappingInfo.pMappings                                     = &m_mapping;

    const auto vertModule = createShaderModule(vkd, device, m_context.getBinaryCollection().get("vert"));
    const auto fragModule = createShaderModule(vkd, device, m_context.getBinaryCollection().get("frag"));

    VkPipelineShaderStageCreateInfo stages[2];
    stages[0]        = initVulkanStructure(m_params.isDirectHeapAccess() ? nullptr : &mappingInfo);
    stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = *vertModule;
    stages[0].pName  = "main";
    stages[1]        = stages[0];
    stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = *fragModule;

    VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    VkPipelineInputAssemblyStateCreateInfo inputAssemblyState = initVulkanStructure();
    inputAssemblyState.topology                               = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    const VkViewport viewport = makeViewport(size, size);
    const VkRect2D scissor    = makeRect2D(size, size);

    VkPipelineViewportStateCreateInfo viewportState = initVulkanStructure();
    viewportState.viewportCount                     = 1u;
    viewportState.pViewports                        = &viewport;
    viewportState.scissorCount                      = 1u;
    viewportState.pScissors                         = &scissor;

    VkPipelineRasterizationStateCreateInfo rasterizationState = initVulkanStructure();
    rasterizationState.polygonMode                            = VK_POLYGON_MODE_FILL;
    rasterizationState.cullMode                               = VK_CULL_MODE_NONE;
    rasterizationState.frontFace                              = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizationState.lineWidth                              = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisampleState = initVulkanStructure();
    multisampleState.rasterizationSamples                 = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencilState = initVulkanStructure();
    depthStencilState.depthTestEnable                       = VK_TRUE;
    depthStencilState.depthCompareOp                        = VK_COMPARE_OP_LESS;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo colorBlendState = initVulkanStructure();
    colorBlendState.attachmentCount                     = 1u;
    colorBlendState.pAttachments                        = &colorBlendAttachment;

    const VkDynamicState dynamicStates = VK_DYNAMIC_STATE_SCISSOR;

    VkPipelineDynamicStateCreateInfo dynamicState = initVulkanStructure();
    dynamicState.dynamicStateCount                = 1u;
    dynamicState.pDynamicStates                   = &dynamicStates;

    VkPipelineRenderingCreateInfo renderingCreateInfo = initVulkanStructure();
    renderingCreateInfo.colorAttachmentCount          = 1u;
    renderingCreateInfo.pColorAttachmentFormats       = &colorFormat;
    renderingCreateInfo.depthAttachmentFormat         = dsFormat;
    renderingCreateInfo.stencilAttachmentFormat       = dsFormat;

    VkPipelineCreateFlags2CreateInfoKHR pipelineFlags = initVulkanStructure(&renderingCreateInfo);
    pipelineFlags.flags                               = VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT;

    VkGraphicsPipelineCreateInfo pipelineCreateInfo = initVulkanStructure(&pipelineFlags);
    pipelineCreateInfo.stageCount                   = 2u;
    pipelineCreateInfo.pStages                      = stages;
    pipelineCreateInfo.pVertexInputState            = &vertexInputState;
    pipelineCreateInfo.pInputAssemblyState          = &inputAssemblyState;
    pipelineCreateInfo.pViewportState               = &viewportState;
    pipelineCreateInfo.pRasterizationState          = &rasterizationState;
    pipelineCreateInfo.pMultisampleState            = &multisampleState;
    pipelineCreateInfo.pDepthStencilState           = &depthStencilState;
    pipelineCreateInfo.pColorBlendState             = &colorBlendState;
    pipelineCreateInfo.pDynamicState                = &dynamicState;
    pipelineCreateInfo.layout                       = VK_NULL_HANDLE;
    const auto pipeline = createGraphicsPipeline(vkd, device, VK_NULL_HANDLE, &pipelineCreateInfo);

    VkPushDataInfoEXT garbagePushDataInfo = initVulkanStructure();
    garbagePushDataInfo.offset            = 0u;
    garbagePushDataInfo.data.address      = &garbagePushData;
    garbagePushDataInfo.data.size         = sizeof(garbagePushData);

    VkPushDataInfoEXT validPushDataInfo = initVulkanStructure();
    validPushDataInfo.offset            = 0u;
    validPushDataInfo.data.address      = &validPushData;
    validPushDataInfo.data.size         = sizeof(validPushData);

    const VkRect2D validScissor = makeRect2D(static_cast<int32_t>(size / 2u), 0, size / 2u, size);

    const auto cmdPool   = makeCommandPool(vkd, device, queueIndex);
    const auto cmdBuffer = allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vkd, *cmdBuffer);
    const VkImageMemoryBarrier attachmentBarriers[] = {
        makeImageMemoryBarrier(0u, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, *colorImage, colorRange),
        makeImageMemoryBarrier(
            0u, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, *dsImage, dsRange),
    };
    cmdPipelineImageMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                      VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                  attachmentBarriers, 2u);
    beginRendering(vkd, *cmdBuffer, *colorView, *dsView, true, makeRect2D(size, size),
                   makeClearValueColorU32(defaultValue, 0u, 0u, 0u), makeClearValueDepthStencil(0.5f, 0u),
                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                   VK_ATTACHMENT_LOAD_OP_CLEAR);
    vkd.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);
    if (m_resourceHeap)
        vkd.cmdBindResourceHeapEXT(*cmdBuffer, &m_resourceHeapInfo);
    if (m_samplerHeap)
        vkd.cmdBindSamplerHeapEXT(*cmdBuffer, &m_samplerHeapInfo);
    vkd.cmdSetScissor(*cmdBuffer, 0u, 1u, &scissor);
    vkd.cmdPushDataEXT(*cmdBuffer, &garbagePushDataInfo);
    vkd.cmdDraw(*cmdBuffer, 3u, 1u, 0u, 0u);
    vkd.cmdSetScissor(*cmdBuffer, 0u, 1u, &validScissor);
    vkd.cmdPushDataEXT(*cmdBuffer, &validPushDataInfo);
    vkd.cmdDraw(*cmdBuffer, 3u, 1u, 0u, 0u);
    endRendering(vkd, *cmdBuffer);
    copyImageToBuffer(vkd, *cmdBuffer, *colorImage, *resultBuffer, tcu::IVec2(size, size));
    endCommandBuffer(vkd, *cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, *cmdBuffer);

    invalidateAlloc(vkd, device, resultBuffer.getAllocation());

    const uint32_t halfWidth = size / 2u;
    const uint32_t *pixels   = static_cast<const uint32_t *>(resultBuffer.getAllocation().getHostPtr());
    garbageResults.resize(size * halfWidth);
    validResults.resize(size * halfWidth);
    for (uint32_t y = 0; y < size; ++y)
    {
        std::memcpy(&garbageResults[y * halfWidth], pixels + y * size, halfWidth * sizeof(uint32_t));
        std::memcpy(&validResults[y * halfWidth], pixels + y * size + halfWidth, halfWidth * sizeof(uint32_t));
    }
}

tcu::TestStatus MappingTestInstance::iterate()
{
    const auto &vkd   = m_context.getDeviceInterface();
    const auto device = m_context.getDevice();
    tcu::TestLog &log = m_context.getTestContext().getLog();

    const uint32_t defaultValue = 0xAu;
    const uint32_t goodValue    = 0x600DF00Du;
    const uint32_t validValue   = m_params.isTexture() ? 0x3F800000u : goodValue;
    uint32_t garbageValue       = defaultValue;
    if (m_params.mappingType == MappingType::HEAP_WITH_INDIRECT_INDEX_ARRAY && !m_params.graphics)
        garbageValue = validValue;

    createResources();

    PushData garbagePushData;
    std::memset(&garbagePushData, 0xff, sizeof(garbagePushData));
    garbagePushData.cond = 0u;
    garbagePushData.z    = 1.0f;

    PushData validPushData;
    std::memset(&validPushData, 0, sizeof(validPushData));
    validPushData.cond = 1u;
    validPushData.z    = 0.0f;

    if (m_params.isIndirect())
    {
        if (m_params.garbageType != GarbageType::PUSH_DATA)
            garbagePushData.unifAddress = getBufferDeviceAddress(vkd, device, m_indirectBuffers[0]->get());
        validPushData.unifAddress = getBufferDeviceAddress(vkd, device, m_indirectBuffers[1]->get());
    }
    else if (m_params.mappingType != MappingType::RESOURCE_HEAP_DATA)
    {
        if (m_params.garbageType == GarbageType::DESCRIPTOR)
            garbagePushData.index = 0u;
        validPushData.index = 1u;
    }

    std::vector<uint32_t> garbageResults;
    std::vector<uint32_t> validResults;
    if (m_params.graphics)
        executeGraphics(garbagePushData, validPushData, garbageResults, validResults);
    else
        executeCompute(garbagePushData, validPushData, garbageResults, validResults);

    bool fail = false;
    for (uint32_t i = 0; i < de::sizeU32(garbageResults); ++i)
    {
        if (garbageResults[i] != garbageValue)
        {
            log << tcu::TestLog::Message << "Garbage result " << i << " expected " << garbageValue << ", but was "
                << garbageResults[i] << tcu::TestLog::EndMessage;
            fail = true;
        }
        if (validResults[i] != validValue)
        {
            log << tcu::TestLog::Message << "Valid result " << i << " expected " << validValue << ", but was "
                << validResults[i] << tcu::TestLog::EndMessage;
            fail = true;
        }
    }

    if (fail)
        return tcu::TestStatus::fail("Fail");

    return tcu::TestStatus::pass("Pass");
}

class MappingTestCase : public vkt::TestCase
{
public:
    MappingTestCase(tcu::TestContext &testCtx, const std::string &name, const MappingTestParams &params)
        : vkt::TestCase(testCtx, name)
        , m_params(params)
    {
    }
    virtual ~MappingTestCase() = default;

    void initPrograms(SourceCollections &programCollection) const override;
    void checkSupport(Context &context) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new MappingTestInstance(context, m_params);
    }

private:
    const MappingTestParams m_params;
};

void MappingTestCase::initPrograms(SourceCollections &programCollection) const
{
    const MappingType mappingType = m_params.mappingType;

    std::string declarations;
    std::string read;
    if (mappingType == MappingType::HEAP_WITH_INDIRECT_INDEX_ARRAY)
    {
        declarations = R"(layout(set = 0, binding = 1) readonly uniform G {
    uvec4 v[16];
} g[8];
)";
        read         = "g[pc.cond].v[0].x";
    }
    else if (mappingType == MappingType::HEAP_UBO)
    {
        declarations = R"(layout(descriptor_heap) readonly uniform U {
    uvec4 v;
} heapUbo[];
)";
        read         = "heapUbo[pc.index].v.x";
    }
    else if (mappingType == MappingType::HEAP_SSBO)
    {
        declarations = R"(layout(descriptor_heap) readonly buffer S {
    uvec4 v;
} heapSsbo[];
)";
        read         = "heapSsbo[pc.index].v.x";
    }
    else if (mappingType == MappingType::HEAP_TEXTURE)
    {
        declarations = R"(layout(descriptor_heap) uniform texture2D heapTex[];
layout(descriptor_heap) uniform sampler heapSampler[];
)";
        read         = "floatBitsToUint(textureLod(sampler2D(heapTex[pc.index], heapSampler[0]), vec2(0.5), 0.0).x)";
    }
    else if (mappingType == MappingType::HEAP_SAMPLER)
    {
        declarations = R"(layout(descriptor_heap) uniform texture2D heapTex[];
layout(descriptor_heap) uniform sampler heapSampler[];
)";
        read         = "floatBitsToUint(textureLod(sampler2D(heapTex[0], heapSampler[pc.index]), vec2(0.5), 0.0).x)";
    }
    else if (mappingType == MappingType::HEAP_STORAGE_IMAGE)
    {
        declarations = R"(layout(descriptor_heap, r32ui) readonly uniform uimage2D heapImg[];
)";
        read         = "imageLoad(heapImg[pc.index], ivec2(0)).x";
    }
    else
    {
        declarations = R"(layout(set = 0, binding = 1) readonly uniform G {
    uvec4 v[16];
} g;
)";
        read         = "g.v[0].x";
    }

    std::string header = "#version 460\n";
    if (m_params.isDirectHeapAccess())
    {
        header += R"(#extension GL_EXT_descriptor_heap : require
#extension GL_EXT_nonuniform_qualifier : require
)";
    }

    const std::string pushConstants = R"(layout(push_constant) uniform PC {
    layout(offset = 16) uint cond;
    uint count;
    uint index;
} pc;
)";

    std::string shader = header;
    if (m_params.graphics)
    {
        shader += "layout(early_fragment_tests) in;\n";
        shader += declarations;
        shader += pushConstants;
        shader += "layout(location = 0) out uint color;\n";
        shader += "\n";
        shader += "void main() {\n";
        shader += "    color = " + read + ";\n";
        shader += "}\n";
    }
    else
    {
        shader += R"(layout(local_size_x = 64) in;
layout(set = 0, binding = 0) buffer Out {
    uint v[64];
} result;

)";
        shader += declarations;
        shader += pushConstants;
        shader += "\n";
        shader += "void main() {\n";
        if (mappingType == MappingType::HEAP_WITH_INDIRECT_INDEX_ARRAY)
            shader += "    result.v[gl_LocalInvocationIndex] = " + read + ";\n";
        else
        {
            shader += "    uint r = 0xA;\n";
            shader += "    if (pc.cond != 0) {\n";
            shader += "        r = " + read + ";\n";
            shader += "    }\n";
            shader += "    result.v[gl_LocalInvocationIndex] = r;\n";
        }
        shader += "}\n";
    }

    const std::string vert = R"(#version 460
layout(push_constant) uniform PC {
    layout(offset = 28) float z;
} pc;

void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, pc.z, 1.0);
}
)";

    const ShaderBuildOptions buildOptions(programCollection.usedVulkanVersion, SPIRV_VERSION_1_6, 0u, true);
    if (m_params.graphics && m_params.isDirectHeapAccess())
    {
        programCollection.glslSources.add("vert") << glu::VertexSource(vert) << buildOptions;
        programCollection.glslSources.add("frag") << glu::FragmentSource(shader) << buildOptions;
    }
    else if (m_params.graphics)
    {
        programCollection.glslSources.add("vert") << glu::VertexSource(vert);
        programCollection.glslSources.add("frag") << glu::FragmentSource(shader);
    }
    else if (m_params.isDirectHeapAccess())
        programCollection.glslSources.add("comp") << glu::ComputeSource(shader) << buildOptions;
    else
        programCollection.glslSources.add("comp") << glu::ComputeSource(shader);
}

void MappingTestCase::checkSupport(Context &context) const
{
    context.requireDeviceFunctionality("VK_EXT_descriptor_heap");
    if (m_params.graphics)
        context.requireDeviceFunctionality("VK_KHR_dynamic_rendering");
    if (m_params.isDirectHeapAccess())
        context.requireDeviceFunctionality("VK_KHR_shader_untyped_pointers");
}

} // namespace

tcu::TestCaseGroup *createDescriptorHeapNoPreloadTests(tcu::TestContext &testCtx)
{
    de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "descriptor_heap_no_preload"));
    de::MovePtr<tcu::TestCaseGroup> unexecutedCodeGroup(new tcu::TestCaseGroup(testCtx, "unexecuted_code"));

    const struct
    {
        TestType testType;
        const char *name;
    } testTypes[] = {
        {TestType::PUSH_DATA_BRANCH, "push_data_branch"},
        {TestType::UBO_BRANCH, "ubo_branch"},
        {TestType::ZERO_TRIP_LOOP, "zero_trip_loop"},
        {TestType::EARLY_RETURN, "early_return"},
        {TestType::INVOCATION_ID_GUARD, "invocation_id_guard"},
        {TestType::CONDITIONAL_FUNCTION_CALL, "conditional_function_call"},
        {TestType::NEVER_TRUE_GUARD, "never_true_guard"},
    };

    for (const auto &testType : testTypes)
    {
        TestParams params;
        params.testType     = testType.testType;
        params.readonlySsbo = false;

        unexecutedCodeGroup->addChild(new PreloadTestCase(testCtx, testType.name, params));
    }
    group->addChild(unexecutedCodeGroup.release());

    const struct
    {
        ResourceType resourceType;
        const char *name;
    } resourceTypes[] = {
        {ResourceType::UBO, "ubo"},
        {ResourceType::TEXTURE, "texture"},
    };

    const struct
    {
        GraphicsTestType testType;
        const char *name;
    } graphicsTestTypes[] = {
        {GraphicsTestType::DEPTH_TEST_FAIL, "depth_test_fail"},
        {GraphicsTestType::STENCIL_TEST_FAIL, "stencil_test_fail"},
        {GraphicsTestType::SCISSOR_ZERO_EXTENT, "scissor_zero_extent"},
        {GraphicsTestType::SCISSOR_OUTSIDE_ATTACHMENT, "scissor_outside_attachment"},
        {GraphicsTestType::SAMPLE_MASK_ZERO, "sample_mask_zero"},
        {GraphicsTestType::CULL_FRONT_AND_BACK, "cull_front_and_back"},
        {GraphicsTestType::DEGENERATE_TRIANGLE, "degenerate_triangle"},
        {GraphicsTestType::OUTSIDE_CLIP_VOLUME, "outside_clip_volume"},
        {GraphicsTestType::RASTERIZER_DISCARD, "rasterizer_discard"},
        {GraphicsTestType::DRAW_ZERO_VERTICES, "draw_zero_vertices"},
        {GraphicsTestType::DRAW_ZERO_INSTANCES, "draw_zero_instances"},
        {GraphicsTestType::DRAW_INDIRECT_ZERO, "draw_indirect_zero"},
        {GraphicsTestType::DRAW_INDIRECT_COUNT_ZERO, "draw_indirect_count_zero"},
        {GraphicsTestType::DRAW_INDEXED_INDIRECT_ZERO, "draw_indexed_indirect_zero"},
        {GraphicsTestType::TERMINATE_INVOCATION, "terminate_invocation"},
        {GraphicsTestType::TASK_EMITS_NO_MESH_TASKS, "task_emits_no_mesh_tasks"},
        {GraphicsTestType::GEOMETRY_EMITS_NO_PRIMITIVES, "geometry_emits_no_primitives"},
    };

    const struct
    {
        TestType testType;
        const char *name;
    } dispatchTestTypes[] = {
        {TestType::DISPATCH_ZERO, "dispatch_zero"},
        {TestType::DISPATCH_ZERO_X, "dispatch_zero_x"},
        {TestType::DISPATCH_INDIRECT_ZERO, "dispatch_indirect_zero"},
        {TestType::DISPATCH_BASE_ZERO, "dispatch_base_zero"},
    };

    de::MovePtr<tcu::TestCaseGroup> unexecutedShaderGroup(new tcu::TestCaseGroup(testCtx, "unexecuted_shader"));
    for (const auto &resourceType : resourceTypes)
    {
        de::MovePtr<tcu::TestCaseGroup> resourceGroup(new tcu::TestCaseGroup(testCtx, resourceType.name));

        for (const auto &testType : graphicsTestTypes)
        {
            GraphicsTestParams params;
            params.testType     = testType.testType;
            params.resourceType = resourceType.resourceType;

            resourceGroup->addChild(new GraphicsTestCase(testCtx, testType.name, params));
        }

        if (resourceType.resourceType == ResourceType::UBO)
        {
            for (const auto &testType : dispatchTestTypes)
            {
                TestParams params;
                params.testType     = testType.testType;
                params.readonlySsbo = false;

                resourceGroup->addChild(new PreloadTestCase(testCtx, testType.name, params));
            }
        }
        unexecutedShaderGroup->addChild(resourceGroup.release());
    }
    group->addChild(unexecutedShaderGroup.release());

    const struct
    {
        bool graphics;
        const char *name;
    } pipelineTypes[] = {
        {false, "compute"},
        {true, "graphics"},
    };

    const struct
    {
        MappingType mappingType;
        GarbageType garbageType;
        const char *name;
    } mappingTestTypes[] = {
        {MappingType::INDIRECT_ADDRESS, GarbageType::PUSH_DATA, "indirect_address_garbage_push_data"},
        {MappingType::INDIRECT_ADDRESS, GarbageType::INDIRECT_DATA, "indirect_address_garbage_indirect_data"},
        {MappingType::HEAP_WITH_PUSH_INDEX, GarbageType::DESCRIPTOR, "push_index_garbage_descriptor"},
        {MappingType::HEAP_WITH_PUSH_INDEX, GarbageType::PUSH_DATA, "push_index_garbage_push_data"},
        {MappingType::HEAP_WITH_INDIRECT_INDEX, GarbageType::PUSH_DATA, "indirect_index_garbage_push_data"},
        {MappingType::HEAP_WITH_INDIRECT_INDEX, GarbageType::DESCRIPTOR, "indirect_index_garbage_descriptor"},
        {MappingType::HEAP_WITH_INDIRECT_INDEX_ARRAY, GarbageType::INDIRECT_DATA,
         "indirect_index_array_garbage_indirect_data"},
        {MappingType::RESOURCE_HEAP_DATA, GarbageType::PUSH_DATA, "resource_heap_data_garbage_push_data"},
        {MappingType::HEAP_UBO, GarbageType::DESCRIPTOR, "heap_ubo_garbage_descriptor"},
        {MappingType::HEAP_UBO, GarbageType::PUSH_DATA, "heap_ubo_garbage_push_data"},
        {MappingType::HEAP_SSBO, GarbageType::DESCRIPTOR, "heap_ssbo_garbage_descriptor"},
        {MappingType::HEAP_SSBO, GarbageType::PUSH_DATA, "heap_ssbo_garbage_push_data"},
        {MappingType::HEAP_TEXTURE, GarbageType::DESCRIPTOR, "heap_texture_garbage_descriptor"},
        {MappingType::HEAP_TEXTURE, GarbageType::PUSH_DATA, "heap_texture_garbage_push_data"},
        {MappingType::HEAP_SAMPLER, GarbageType::DESCRIPTOR, "heap_sampler_garbage_descriptor"},
        {MappingType::HEAP_SAMPLER, GarbageType::PUSH_DATA, "heap_sampler_garbage_push_data"},
        {MappingType::HEAP_STORAGE_IMAGE, GarbageType::DESCRIPTOR, "heap_storage_image_garbage_descriptor"},
        {MappingType::HEAP_STORAGE_IMAGE, GarbageType::PUSH_DATA, "heap_storage_image_garbage_push_data"},
    };

    const struct
    {
        TestType testType;
        const char *name;
    } readonlySsboTestTypes[] = {
        {TestType::PUSH_DATA_BRANCH, "push_data_branch"},       {TestType::UBO_BRANCH, "ubo_branch"},
        {TestType::ZERO_TRIP_LOOP, "zero_trip_loop"},           {TestType::EARLY_RETURN, "early_return"},
        {TestType::INVOCATION_ID_GUARD, "invocation_id_guard"},
    };

    de::MovePtr<tcu::TestCaseGroup> mappingSourcesGroup(new tcu::TestCaseGroup(testCtx, "mapping_sources"));
    for (const auto &pipelineType : pipelineTypes)
    {
        de::MovePtr<tcu::TestCaseGroup> pipelineGroup(new tcu::TestCaseGroup(testCtx, pipelineType.name));

        for (const auto &testType : mappingTestTypes)
        {
            MappingTestParams params;
            params.mappingType = testType.mappingType;
            params.garbageType = testType.garbageType;
            params.graphics    = pipelineType.graphics;

            pipelineGroup->addChild(new MappingTestCase(testCtx, testType.name, params));
        }
        mappingSourcesGroup->addChild(pipelineGroup.release());
    }

    de::MovePtr<tcu::TestCaseGroup> readonlySsboGroup(new tcu::TestCaseGroup(testCtx, "readonly_ssbo"));
    for (const auto &testType : readonlySsboTestTypes)
    {
        TestParams params;
        params.testType     = testType.testType;
        params.readonlySsbo = true;

        readonlySsboGroup->addChild(new PreloadTestCase(testCtx, testType.name, params));
    }
    mappingSourcesGroup->addChild(readonlySsboGroup.release());
    group->addChild(mappingSourcesGroup.release());

    const struct
    {
        TestType testType;
        const char *name;
    } outOfBoundsTestTypes[] = {
        {TestType::DECLARED_BLOCK_TOO_LARGE, "declared_block_too_large"},
        {TestType::FAR_CONSTANT_OFFSET, "far_constant_offset"},
        {TestType::FAR_DYNAMIC_INDEX, "far_dynamic_index"},
    };

    de::MovePtr<tcu::TestCaseGroup> outOfBoundsGroup(new tcu::TestCaseGroup(testCtx, "out_of_bounds"));
    for (const auto &testType : outOfBoundsTestTypes)
    {
        TestParams params;
        params.testType     = testType.testType;
        params.readonlySsbo = false;

        outOfBoundsGroup->addChild(new PreloadTestCase(testCtx, testType.name, params));
    }
    group->addChild(outOfBoundsGroup.release());

    return group.release();
}

} // namespace BindingModel
} // namespace vkt
