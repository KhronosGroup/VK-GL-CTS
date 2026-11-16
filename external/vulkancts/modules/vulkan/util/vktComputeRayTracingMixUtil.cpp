/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2026 The Khronos Group Inc.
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
 * \brief Tests mixing compute and ray tracing work in a command buffer
 *//*--------------------------------------------------------------------*/

#include "vktComputeRayTracingMixUtil.hpp"

#ifndef CTS_USES_VULKANSC

#include "vktTestCaseUtil.hpp"
#include "vktTestGroupUtil.hpp"

#include "vkBarrierUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkBuilderUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkComputePipelineConstructionUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkRayTracingUtil.hpp"
#include "vkTypeUtil.hpp"

#include "tcuTestLog.hpp"

#include "deSTLUtil.hpp"

#include <algorithm>
#include <cstring>
#include <iomanip>
#include <memory>
#include <sstream>
#include <vector>

#endif // CTS_USES_VULKANSC

namespace vkt
{
namespace ComputeRayTracingMix
{

#ifndef CTS_USES_VULKANSC

using namespace vk;

namespace
{

// TEST MECHANISM:
//
// Ray tracing pipelines run on the same hardware as compute dispatches on many implementations, and a raygen-only
// pipeline is very compute-like. Drivers may track state for both bind points together (shader registers, descriptor
// pointers, push constants) and forget to re-emit the state of one bind point after work or binds in the other one.
// Compute shader objects take different paths than compute pipelines in some drivers, and so do commands that the
// driver implements with internal compute shaders (barriers, buffer fills, buffer copies), which may rebind the
// app's compute state when they finish.
//
// Each test case records a sequence of commands in a single command buffer, for example:
//
//     bind ray tracing pipeline, trace rays, bind compute shader object, trace rays
//
// Descriptors and push constants for both bind points are set once at the start, so the sequence only works if the
// implementation keeps them for each bind point. Some sequences set them again for one bind point, with the same
// values, between work on the other bind point:
//
//     bind ray tracing pipeline, trace rays, bind compute descriptors, trace rays
//
// That checks drivers do not let state commands for one bind point clobber the state of the other one, for example by
// writing them to hardware registers shared by both bind points as soon as they are recorded. No barriers are recorded
// between work commands, except for the "barrier" command in the sequence itself: extra barriers could make the driver
// re-emit state.
//
// Shaders:
//
//     ray tracing (raygen, or miss after traceRayEXT() in the "with_as" variants):
//         atomicAdd(rtBuffer.counter, pc.rtValue);       // pc.rtValue == 1 at push constant offset 0
//     compute:
//         atomicAdd(compBuffer.counter, pc.compValue);   // pc.compValue == 1<<16 at push constant offset 4
//
// Every trace launches a single ray and every dispatch runs a single invocation. The atomics make work items in
// different commands race-free without barriers.
//
// The two counters live in separate buffers bound to separate bind points. If the wrong shader runs or uses the
// descriptors or push constants of the other bind point, the increment lands in the wrong buffer or has the wrong
// value. The low 16 bits of each counter count ray tracing increments and the high 16 bits count compute increments.
// For example, "rtpipe_trace_compso_trace" expects 2 in the ray tracing buffer and 0 in the compute buffer. If the
// second trace runs the compute shader with the ray tracing descriptors, the ray tracing buffer contains 0x00010001
// (1 trace and 1 dispatch).
//
// Variants:
// - Command sequence: binds ("rtpipe", "comppipe", "compso"), state commands ("rtdesc", "compdesc", "rtpc",
//   "comppc") and commands ("trace", "disp", "barrier", "fill", "copy"). "rtdesc" and "compdesc" bind the descriptor
//   set (or set the descriptor buffer offset) of one bind point again, and "rtpc" and "comppc" push its push constant
//   range again, with the same values as at the start. "barrier" uses the stages of the closest work commands before and after it. "fill" and "copy" work on
//   scratch buffers big enough for drivers to prefer compute shaders for them.
// - "indirect_trace": vkCmdTraceRaysIndirectKHR instead of vkCmdTraceRaysKHR.
// - "descriptor_buffer": descriptor buffers instead of descriptor sets.
// - "with_as": raygen calls traceRayEXT() on a TLAS whose only triangle is behind the ray origin, and the miss shader
//   increments the counter. Without it, the pipeline only has a raygen shader that increments the counter.

enum class Cmd
{
    BIND_RT_PIPELINE = 0,
    BIND_COMPUTE_PIPELINE,
    BIND_COMPUTE_SHADER_OBJECT,
    TRACE,
    DISPATCH,
    BARRIER,
    FILL_BUFFER,
    COPY_BUFFER,
    SET_RT_DESCRIPTORS,
    SET_COMPUTE_DESCRIPTORS,
    PUSH_RT_CONSTANTS,
    PUSH_COMPUTE_CONSTANTS,
};

enum class TraceType
{
    DIRECT = 0,
    INDIRECT,
};

enum class DescriptorMode
{
    SETS = 0,
    BUFFER,
};

enum class RTShaders
{
    RAYGEN_ONLY = 0,
    WITH_AS,
};

struct TestParams
{
    std::vector<Cmd> sequence;
    TraceType traceType;
    DescriptorMode descriptorMode;
    RTShaders rtShaders;

    uint32_t countCmds(Cmd cmd) const
    {
        return static_cast<uint32_t>(std::count(sequence.begin(), sequence.end(), cmd));
    }

    bool hasCmd(Cmd cmd) const
    {
        return (countCmds(cmd) > 0u);
    }

    bool useDescriptorBuffer() const
    {
        return (descriptorMode == DescriptorMode::BUFFER);
    }

    bool useAS() const
    {
        return (rtShaders == RTShaders::WITH_AS);
    }

    std::string getTestName() const;
};

using TestParamsPtr = std::shared_ptr<const TestParams>;

std::string getCmdName(Cmd cmd, TraceType traceType)
{
    switch (cmd)
    {
    case Cmd::BIND_RT_PIPELINE:
        return "rtpipe";
    case Cmd::BIND_COMPUTE_PIPELINE:
        return "comppipe";
    case Cmd::BIND_COMPUTE_SHADER_OBJECT:
        return "compso";
    case Cmd::TRACE:
        return ((traceType == TraceType::INDIRECT) ? "indirect_trace" : "trace");
    case Cmd::DISPATCH:
        return "disp";
    case Cmd::BARRIER:
        return "barrier";
    case Cmd::FILL_BUFFER:
        return "fill";
    case Cmd::COPY_BUFFER:
        return "copy";
    case Cmd::SET_RT_DESCRIPTORS:
        return "rtdesc";
    case Cmd::SET_COMPUTE_DESCRIPTORS:
        return "compdesc";
    case Cmd::PUSH_RT_CONSTANTS:
        return "rtpc";
    case Cmd::PUSH_COMPUTE_CONSTANTS:
        return "comppc";
    default:
        break;
    }

    DE_ASSERT(false);
    return "";
}

std::string TestParams::getTestName() const
{
    std::string name;

    for (const auto cmd : sequence)
    {
        if (!name.empty())
            name += "_";
        name += getCmdName(cmd, traceType);
    }

    if (useDescriptorBuffer())
        name += "_descriptor_buffer";

    if (useAS())
        name += "_with_as";

    return name;
}

constexpr uint32_t kRTIncrement      = 1u;
constexpr uint32_t kComputeIncrement = (1u << 16);
constexpr uint32_t kRTCountMask      = kComputeIncrement - 1u;
constexpr VkDeviceSize kScratchSize  = 1024u * 1024u;

constexpr VkShaderStageFlags kRTStages =
    static_cast<VkShaderStageFlags>(VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR);

// Push constant ranges, identical in all layouts and in the compute shader object. Ray tracing shaders read the value
// at offset 0 and compute shaders read the value at offset 4, so stale or mixed up push constants show up as wrong
// increments.
std::vector<VkPushConstantRange> getPushConstantRanges()
{
    return std::vector<VkPushConstantRange>{
        makePushConstantRange(kRTStages, 0u, DE_SIZEOF32(uint32_t)),
        makePushConstantRange(VK_SHADER_STAGE_COMPUTE_BIT, DE_SIZEOF32(uint32_t), DE_SIZEOF32(uint32_t)),
    };
}

// Returns the pipeline stage of the closest work command before or after the given position in the sequence. Used to
// choose the source and destination stages of "barrier" commands, so they match the surrounding work.
VkPipelineStageFlags getClosestWorkStage(const std::vector<Cmd> &sequence, size_t pos, bool after)
{
    const int step = (after ? 1 : -1);

    for (int i = static_cast<int>(pos) + step; i >= 0 && i < static_cast<int>(sequence.size()); i += step)
    {
        if (sequence.at(i) == Cmd::TRACE)
            return VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
        if (sequence.at(i) == Cmd::DISPATCH)
            return VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    }

    // Barriers must sit between two work commands.
    DE_ASSERT(false);
    return VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
}

void checkSupport(Context &context, TestParamsPtr params)
{
    context.requireDeviceFunctionality("VK_KHR_ray_tracing_pipeline");

    if (params->hasCmd(Cmd::BIND_COMPUTE_SHADER_OBJECT))
        context.requireDeviceFunctionality("VK_EXT_shader_object");

    if (params->traceType == TraceType::INDIRECT &&
        !context.getRayTracingPipelineFeatures().rayTracingPipelineTraceRaysIndirect)
        TCU_THROW(NotSupportedError, "rayTracingPipelineTraceRaysIndirect not supported");

    if (params->useDescriptorBuffer())
        context.requireDeviceFunctionality("VK_EXT_descriptor_buffer");
}

void initPrograms(SourceCollections &programCollection, TestParamsPtr params)
{
    const ShaderBuildOptions rtBuildOptions(programCollection.usedVulkanVersion, SPIRV_VERSION_1_4, 0u, true);

    const std::string counterDecl = "layout(set=0, binding=0, std430) buffer CounterBlock { uint counter; } buf;\n";
    const std::string rtPCDecl    = "layout(push_constant, std430) uniform PCBlock { uint rtValue; } pc;\n";
    const std::string rtIncrement = "    atomicAdd(buf.counter, pc.rtValue);\n";

    {
        std::ostringstream rgen;
        rgen << "#version 460\n"
             << "#extension GL_EXT_ray_tracing : require\n";

        if (params->useAS())
        {
            rgen << "layout(set=0, binding=1) uniform accelerationStructureEXT topLevelAS;\n"
                 << "layout(location=0) rayPayloadEXT uint payload;\n"
                 << "void main()\n"
                 << "{\n"
                 << "    const vec3 origin = vec3(0.0, 0.0, 0.0);\n"
                 << "    const vec3 direction = vec3(0.0, 0.0, 1.0);\n"
                 << "    traceRayEXT(topLevelAS, gl_RayFlagsNoneEXT, 0xFF, 0, 0, 0, origin, 0.0, direction, 10.0, 0);\n"
                 << "}\n";
        }
        else
        {
            rgen << counterDecl << rtPCDecl << "void main()\n"
                 << "{\n"
                 << rtIncrement << "}\n";
        }

        programCollection.glslSources.add("rgen") << glu::RaygenSource(rgen.str()) << rtBuildOptions;
    }

    if (params->useAS())
    {
        std::ostringstream miss;
        miss << "#version 460\n"
             << "#extension GL_EXT_ray_tracing : require\n"
             << "layout(location=0) rayPayloadInEXT uint payload;\n"
             << counterDecl << rtPCDecl << "void main()\n"
             << "{\n"
             << rtIncrement << "}\n";
        programCollection.glslSources.add("miss") << glu::MissSource(miss.str()) << rtBuildOptions;
    }

    {
        std::ostringstream comp;
        comp << "#version 460\n"
             << "layout(local_size_x=1, local_size_y=1, local_size_z=1) in;\n"
             << counterDecl
             << "layout(push_constant, std430) uniform PCBlock { layout(offset=4) uint compValue; } pc;\n"
             << "void main()\n"
             << "{\n"
             << "    atomicAdd(buf.counter, pc.compValue);\n"
             << "}\n";
        programCollection.glslSources.add("comp") << glu::ComputeSource(comp.str());
    }
}

// Builds a TLAS with a single triangle behind the ray origin, in its own command buffer.
std::unique_ptr<TopLevelAccelerationStructure> buildTLAS(const ContextCommonData &ctx)
{
    const CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    beginCommandBuffer(ctx.vkd, cmdBuffer);

    const std::vector<tcu::Vec3> triangle{
        tcu::Vec3(0.0f, -1.0f, -5.0f),
        tcu::Vec3(-1.0f, 1.0f, -5.0f),
        tcu::Vec3(1.0f, 1.0f, -5.0f),
    };

    const AccelerationStructBufferProperties bufferProps;

    auto blas = makeBottomLevelAccelerationStructure();
    blas->addGeometry(triangle, true /*triangles*/);
    blas->createAndBuild(ctx.vkd, ctx.device, cmdBuffer, ctx.allocator, bufferProps);

    auto tlas = makeTopLevelAccelerationStructure();
    tlas->setInstanceCount(1u);
    tlas->addInstance(de::SharedPtr<BottomLevelAccelerationStructure>(blas.release()));
    tlas->createAndBuild(ctx.vkd, ctx.device, cmdBuffer, ctx.allocator, bufferProps);

    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    return std::unique_ptr<TopLevelAccelerationStructure>(tlas.release());
}

// Checks the counter in one of the buffers and logs a message if it does not match. Returns true if it matches.
bool checkCounter(tcu::TestLog &log, const std::string &bufferDesc, uint32_t counter, uint32_t expectedTraces,
                  uint32_t expectedDispatches)
{
    const uint32_t expected = expectedTraces * kRTIncrement + expectedDispatches * kComputeIncrement;

    if (counter == expected)
        return true;

    const uint32_t foundTraces     = (counter & kRTCountMask) / kRTIncrement;
    const uint32_t foundDispatches = counter / kComputeIncrement;

    std::ostringstream msg;
    msg << "Unexpected counter in the buffer bound for " << bufferDesc << ": expected " << expectedTraces
        << " ray tracing dispatches and " << expectedDispatches << " compute dispatches but found " << foundTraces
        << " ray tracing dispatches and " << foundDispatches << " compute dispatches (counter value 0x" << std::hex
        << std::setw(8) << std::setfill('0') << counter << ")";
    log << tcu::TestLog::Message << msg.str() << tcu::TestLog::EndMessage;

    return false;
}

tcu::TestStatus testFunction(Context &context, TestParamsPtr params)
{
    const auto ctx           = context.getContextCommonData();
    const auto &binaries     = context.getBinaryCollection();
    const auto &sequence     = params->sequence;
    const auto useDB         = params->useDescriptorBuffer();
    const auto useAS         = params->useAS();
    const auto rtBindPoint   = VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR;
    const auto compBindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;

    // Device addresses are only needed for the descriptor buffer variants.
    const VkMemoryAllocateFlags addressAllocFlags =
        (useDB ? static_cast<VkMemoryAllocateFlags>(VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT) : 0u);
    const VkBufferUsageFlags addressUsage =
        (useDB ? static_cast<VkBufferUsageFlags>(VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) : 0u);

    // Counter buffers, starting at zero.
    const auto counterSize = static_cast<VkDeviceSize>(sizeof(uint32_t));
    const auto counterBufferInfo =
        makeBufferCreateInfo(counterSize, (VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | addressUsage));

    const auto makeCounterBuffer = [&]()
    {
        std::unique_ptr<BufferWithMemory> buffer(new BufferWithMemory(
            ctx.vkd, ctx.device, ctx.allocator, counterBufferInfo, HostIntent::RW, true, addressAllocFlags));
        auto &alloc = buffer->getAllocation();
        std::memset(alloc.getHostPtr(), 0, static_cast<size_t>(counterSize));
        flushAlloc(ctx.vkd, ctx.device, alloc);
        return buffer;
    };

    const auto rtCounterBuffer   = makeCounterBuffer();
    const auto compCounterBuffer = makeCounterBuffer();

    // Set layouts, pipeline layouts and push constants.
    const VkDescriptorSetLayoutCreateFlags setLayoutFlags =
        (useDB ?
             static_cast<VkDescriptorSetLayoutCreateFlags>(VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT) :
             0u);

    DescriptorSetLayoutBuilder rtSetLayoutBuilder;
    rtSetLayoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kRTStages);
    if (useAS)
        rtSetLayoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
                                            VK_SHADER_STAGE_RAYGEN_BIT_KHR);
    const auto rtSetLayout = rtSetLayoutBuilder.build(ctx.vkd, ctx.device, setLayoutFlags);

    DescriptorSetLayoutBuilder compSetLayoutBuilder;
    compSetLayoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT);
    const auto compSetLayout = compSetLayoutBuilder.build(ctx.vkd, ctx.device, setLayoutFlags);

    const auto pcRanges     = getPushConstantRanges();
    const auto &rtPCRange   = pcRanges.at(0);
    const auto &compPCRange = pcRanges.at(1);

    const auto rtPipelineLayout = makePipelineLayout(ctx.vkd, ctx.device, 1u, &rtSetLayout.get(), de::sizeU32(pcRanges),
                                                     de::dataOrNull(pcRanges));
    const auto compPipelineLayout = makePipelineLayout(ctx.vkd, ctx.device, 1u, &compSetLayout.get(),
                                                       de::sizeU32(pcRanges), de::dataOrNull(pcRanges));

    // Acceleration structure.
    std::unique_ptr<TopLevelAccelerationStructure> tlas;
    if (useAS)
        tlas = buildTLAS(ctx);

    // Ray tracing pipeline and shader binding tables.
    const VkPipelineCreateFlags pipelineFlags =
        (useDB ? static_cast<VkPipelineCreateFlags>(VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT) : 0u);

    const auto rtProperties  = makeRayTracingProperties(ctx.vki, ctx.physicalDevice);
    const auto handleSize    = rtProperties->getShaderGroupHandleSize();
    const auto baseAlignment = rtProperties->getShaderGroupBaseAlignment();

    RayTracingPipeline rtPipelineBuilder;
    rtPipelineBuilder.setCreateFlags(pipelineFlags);
    rtPipelineBuilder.addShader(VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                                createShaderModule(ctx.vkd, ctx.device, binaries.get("rgen")), 0u);
    if (useAS)
        rtPipelineBuilder.addShader(VK_SHADER_STAGE_MISS_BIT_KHR,
                                    createShaderModule(ctx.vkd, ctx.device, binaries.get("miss")), 1u);
    const auto rtPipeline = rtPipelineBuilder.createPipeline(ctx.vkd, ctx.device, *rtPipelineLayout);

    const auto makeSBT = [&](uint32_t group, std::unique_ptr<BufferWithMemory> &sbt)
    {
        sbt.reset(rtPipelineBuilder
                      .createShaderBindingTable(ctx.vkd, ctx.device, *rtPipeline, ctx.allocator, handleSize,
                                                baseAlignment, group, 1u)
                      .release());
        const auto address = getBufferDeviceAddress(ctx.vkd, ctx.device, sbt->get(), 0ull);
        return makeStridedDeviceAddressRegionKHR(address, handleSize, handleSize);
    };

    std::unique_ptr<BufferWithMemory> raygenSBT;
    std::unique_ptr<BufferWithMemory> missSBT;
    const auto raygenRegion = makeSBT(0u, raygenSBT);
    const auto missRegion   = (useAS ? makeSBT(1u, missSBT) : makeStridedDeviceAddressRegionKHR(0ull, 0ull, 0ull));
    const auto hitRegion    = makeStridedDeviceAddressRegionKHR(0ull, 0ull, 0ull);
    const auto callRegion   = makeStridedDeviceAddressRegionKHR(0ull, 0ull, 0ull);

    // Indirect trace parameters: a single ray, like the direct traces.
    std::unique_ptr<BufferWithMemory> indirectBuffer;
    VkDeviceAddress indirectAddress = 0ull;
    if (params->traceType == TraceType::INDIRECT)
    {
        const VkTraceRaysIndirectCommandKHR traceCmd{1u, 1u, 1u};
        const auto indirectUsage = (VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
        const auto indirectBufferInfo = makeBufferCreateInfo(DE_SIZEOF32(traceCmd), indirectUsage);
        indirectBuffer.reset(new BufferWithMemory(ctx.vkd, ctx.device, ctx.allocator, indirectBufferInfo, HostIntent::W,
                                                  true, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT));
        auto &alloc = indirectBuffer->getAllocation();
        std::memcpy(alloc.getHostPtr(), &traceCmd, sizeof(traceCmd));
        flushAlloc(ctx.vkd, ctx.device, alloc);
        indirectAddress = getBufferDeviceAddress(ctx.vkd, ctx.device, indirectBuffer->get(), 0ull);
    }

    // Compute pipeline and shader object, as needed. Their internal pipeline layouts are compatible with
    // compPipelineLayout, which is used to bind descriptors and push constants.
    const auto makeComputeWrapper = [&](ComputePipelineConstructionType constructionType)
    {
        std::unique_ptr<ComputePipelineWrapper> wrapper(
            new ComputePipelineWrapper(ctx.vkd, ctx.device, constructionType, binaries.get("comp")));
        wrapper->setDescriptorSetLayout(*compSetLayout);
        for (const auto &range : pcRanges)
            wrapper->addPushConstantRange(range);
        wrapper->setPipelineCreateFlags(pipelineFlags);
        wrapper->buildPipeline();
        return wrapper;
    };

    std::unique_ptr<ComputePipelineWrapper> compPipeline;
    if (params->hasCmd(Cmd::BIND_COMPUTE_PIPELINE))
        compPipeline = makeComputeWrapper(COMPUTE_PIPELINE_CONSTRUCTION_TYPE_PIPELINE);

    std::unique_ptr<ComputePipelineWrapper> compShader;
    if (params->hasCmd(Cmd::BIND_COMPUTE_SHADER_OBJECT))
        compShader = makeComputeWrapper(COMPUTE_PIPELINE_CONSTRUCTION_TYPE_SHADER_OBJECT_SPIRV);

    // Scratch buffers for the fill and copy commands.
    const auto scratchBufferInfo =
        makeBufferCreateInfo(kScratchSize, (VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    std::unique_ptr<BufferWithMemory> scratchSrcBuffer;
    std::unique_ptr<BufferWithMemory> scratchDstBuffer;
    if (params->hasCmd(Cmd::FILL_BUFFER) || params->hasCmd(Cmd::COPY_BUFFER))
        scratchDstBuffer.reset(
            new BufferWithMemory(ctx.vkd, ctx.device, ctx.allocator, scratchBufferInfo, MemoryRequirement::Any));
    if (params->hasCmd(Cmd::COPY_BUFFER))
        scratchSrcBuffer.reset(
            new BufferWithMemory(ctx.vkd, ctx.device, ctx.allocator, scratchBufferInfo, MemoryRequirement::Any));

    // Descriptors: either sets or a descriptor buffer with the ray tracing set followed by the compute set.
    Move<VkDescriptorPool> descriptorPool;
    Move<VkDescriptorSet> rtSet;
    Move<VkDescriptorSet> compSet;

    std::unique_ptr<BufferWithMemory> descriptorBuffer;
    VkBufferUsageFlags descriptorBufferUsage = 0u;
    VkDeviceSize compSetOffset               = 0ull;

    if (useDB)
    {
        const auto &dbProperties = context.getDescriptorBufferPropertiesEXT();
        const auto storageBufferDescSize =
            (context.getDeviceFeatures().robustBufferAccess ? dbProperties.robustStorageBufferDescriptorSize :
                                                              dbProperties.storageBufferDescriptorSize);

        VkDeviceSize rtSetSize   = 0ull;
        VkDeviceSize compSetSize = 0ull;
        ctx.vkd.getDescriptorSetLayoutSizeEXT(ctx.device, *rtSetLayout, &rtSetSize);
        ctx.vkd.getDescriptorSetLayoutSizeEXT(ctx.device, *compSetLayout, &compSetSize);

        compSetOffset = de::roundUp(rtSetSize, dbProperties.descriptorBufferOffsetAlignment);

        descriptorBufferUsage =
            (VK_BUFFER_USAGE_RESOURCE_DESCRIPTOR_BUFFER_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
        const auto descriptorBufferInfo = makeBufferCreateInfo(compSetOffset + compSetSize, descriptorBufferUsage);
        descriptorBuffer.reset(new BufferWithMemory(ctx.vkd, ctx.device, ctx.allocator, descriptorBufferInfo,
                                                    HostIntent::W, true, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT));

        auto &dbAlloc = descriptorBuffer->getAllocation();
        auto dbData   = reinterpret_cast<uint8_t *>(dbAlloc.getHostPtr());
        std::memset(dbData, 0, static_cast<size_t>(compSetOffset + compSetSize));

        const auto writeDescriptor = [&](VkDescriptorSetLayout setLayout, VkDeviceSize setOffset, uint32_t binding,
                                         const VkDescriptorGetInfoEXT &getInfo, size_t descriptorSize)
        {
            VkDeviceSize bindingOffset = 0ull;
            ctx.vkd.getDescriptorSetLayoutBindingOffsetEXT(ctx.device, setLayout, binding, &bindingOffset);
            ctx.vkd.getDescriptorEXT(ctx.device, &getInfo, descriptorSize, dbData + setOffset + bindingOffset);
        };

        const auto writeCounterDescriptor =
            [&](VkDescriptorSetLayout setLayout, VkDeviceSize setOffset, const BufferWithMemory &counterBuffer)
        {
            VkDescriptorAddressInfoEXT addressInfo = initVulkanStructure();
            addressInfo.address = getBufferDeviceAddress(ctx.vkd, ctx.device, counterBuffer.get(), 0ull);
            addressInfo.range   = counterSize;

            VkDescriptorGetInfoEXT getInfo = initVulkanStructure();
            getInfo.type                   = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            getInfo.data.pStorageBuffer    = &addressInfo;

            writeDescriptor(setLayout, setOffset, 0u, getInfo, storageBufferDescSize);
        };

        writeCounterDescriptor(*rtSetLayout, 0ull, *rtCounterBuffer);
        writeCounterDescriptor(*compSetLayout, compSetOffset, *compCounterBuffer);

        if (useAS)
        {
            const VkAccelerationStructureDeviceAddressInfoKHR asAddressInfo = {
                VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, // VkStructureType sType;
                nullptr,                                                          // const void* pNext;
                *tlas->getPtr(), // VkAccelerationStructureKHR accelerationStructure;
            };

            VkDescriptorGetInfoEXT getInfo = initVulkanStructure();
            getInfo.type                   = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            getInfo.data.accelerationStructure =
                ctx.vkd.getAccelerationStructureDeviceAddressKHR(ctx.device, &asAddressInfo);

            writeDescriptor(*rtSetLayout, 0ull, 1u, getInfo, dbProperties.accelerationStructureDescriptorSize);
        }

        flushAlloc(ctx.vkd, ctx.device, dbAlloc);
    }
    else
    {
        DescriptorPoolBuilder poolBuilder;
        poolBuilder.addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2u);
        if (useAS)
            poolBuilder.addType(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR);
        descriptorPool = poolBuilder.build(ctx.vkd, ctx.device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 2u);

        rtSet   = makeDescriptorSet(ctx.vkd, ctx.device, *descriptorPool, *rtSetLayout);
        compSet = makeDescriptorSet(ctx.vkd, ctx.device, *descriptorPool, *compSetLayout);

        const auto binding         = DescriptorSetUpdateBuilder::Location::binding;
        const auto rtCounterInfo   = makeDescriptorBufferInfo(rtCounterBuffer->get(), 0ull, counterSize);
        const auto compCounterInfo = makeDescriptorBufferInfo(compCounterBuffer->get(), 0ull, counterSize);

        DescriptorSetUpdateBuilder updateBuilder;
        updateBuilder.writeSingle(*rtSet, binding(0u), VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &rtCounterInfo);
        updateBuilder.writeSingle(*compSet, binding(0u), VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &compCounterInfo);

        VkWriteDescriptorSetAccelerationStructureKHR asWriteInfo = initVulkanStructure();
        if (useAS)
        {
            asWriteInfo.accelerationStructureCount = 1u;
            asWriteInfo.pAccelerationStructures    = tlas->getPtr();
            updateBuilder.writeSingle(*rtSet, binding(1u), VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, &asWriteInfo);
        }

        updateBuilder.update(ctx.vkd, ctx.device);
    }

    // Record and run the sequence.
    const CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    beginCommandBuffer(ctx.vkd, cmdBuffer);

    // Descriptors and push constants for each bind point. They are set for both bind points at the start, and some
    // sequences set them again for one bind point.
    const uint32_t bufferIndex     = 0u;
    const VkDeviceSize rtSetOffset = 0ull;

    const auto setRTDescriptors = [&]()
    {
        if (useDB)
            ctx.vkd.cmdSetDescriptorBufferOffsetsEXT(cmdBuffer, rtBindPoint, *rtPipelineLayout, 0u, 1u, &bufferIndex,
                                                     &rtSetOffset);
        else
            ctx.vkd.cmdBindDescriptorSets(cmdBuffer, rtBindPoint, *rtPipelineLayout, 0u, 1u, &rtSet.get(), 0u, nullptr);
    };

    const auto setCompDescriptors = [&]()
    {
        if (useDB)
            ctx.vkd.cmdSetDescriptorBufferOffsetsEXT(cmdBuffer, compBindPoint, *compPipelineLayout, 0u, 1u,
                                                     &bufferIndex, &compSetOffset);
        else
            ctx.vkd.cmdBindDescriptorSets(cmdBuffer, compBindPoint, *compPipelineLayout, 0u, 1u, &compSet.get(), 0u,
                                          nullptr);
    };

    const auto pushRTConstants = [&]()
    {
        ctx.vkd.cmdPushConstants(cmdBuffer, *rtPipelineLayout, rtPCRange.stageFlags, rtPCRange.offset, rtPCRange.size,
                                 &kRTIncrement);
    };

    const auto pushCompConstants = [&]()
    {
        ctx.vkd.cmdPushConstants(cmdBuffer, *compPipelineLayout, compPCRange.stageFlags, compPCRange.offset,
                                 compPCRange.size, &kComputeIncrement);
    };

    if (useDB)
    {
        const VkDescriptorBufferBindingInfoEXT bindingInfo = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_BUFFER_BINDING_INFO_EXT,                       // VkStructureType sType;
            nullptr,                                                                    // void* pNext;
            getBufferDeviceAddress(ctx.vkd, ctx.device, descriptorBuffer->get(), 0ull), // VkDeviceAddress address;
            descriptorBufferUsage,                                                      // VkBufferUsageFlags usage;
        };
        ctx.vkd.cmdBindDescriptorBuffersEXT(cmdBuffer, 1u, &bindingInfo);
    }

    setRTDescriptors();
    setCompDescriptors();
    pushRTConstants();
    pushCompConstants();

    for (size_t i = 0; i < sequence.size(); ++i)
    {
        switch (sequence.at(i))
        {
        case Cmd::BIND_RT_PIPELINE:
            ctx.vkd.cmdBindPipeline(cmdBuffer, rtBindPoint, *rtPipeline);
            break;
        case Cmd::BIND_COMPUTE_PIPELINE:
            compPipeline->bind(cmdBuffer);
            break;
        case Cmd::BIND_COMPUTE_SHADER_OBJECT:
            compShader->bind(cmdBuffer);
            break;
        case Cmd::TRACE:
            if (params->traceType == TraceType::INDIRECT)
                cmdTraceRaysIndirect(ctx.vkd, cmdBuffer, &raygenRegion, &missRegion, &hitRegion, &callRegion,
                                     indirectAddress);
            else
                cmdTraceRays(ctx.vkd, cmdBuffer, &raygenRegion, &missRegion, &hitRegion, &callRegion, 1u, 1u, 1u);
            break;
        case Cmd::DISPATCH:
            ctx.vkd.cmdDispatch(cmdBuffer, 1u, 1u, 1u);
            break;
        case Cmd::BARRIER:
        {
            const auto srcStage = getClosestWorkStage(sequence, i, false);
            const auto dstStage = getClosestWorkStage(sequence, i, true);
            const auto barrier =
                makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT));
            cmdPipelineMemoryBarrier(ctx.vkd, cmdBuffer, srcStage, dstStage, &barrier);
            break;
        }
        case Cmd::FILL_BUFFER:
            ctx.vkd.cmdFillBuffer(cmdBuffer, scratchDstBuffer->get(), 0ull, VK_WHOLE_SIZE, 0xABCDABCDu);
            break;
        case Cmd::COPY_BUFFER:
        {
            const auto region = makeBufferCopy(0ull, 0ull, kScratchSize);
            ctx.vkd.cmdCopyBuffer(cmdBuffer, scratchSrcBuffer->get(), scratchDstBuffer->get(), 1u, &region);
            break;
        }
        case Cmd::SET_RT_DESCRIPTORS:
            setRTDescriptors();
            break;
        case Cmd::SET_COMPUTE_DESCRIPTORS:
            setCompDescriptors();
            break;
        case Cmd::PUSH_RT_CONSTANTS:
            pushRTConstants();
            break;
        case Cmd::PUSH_COMPUTE_CONSTANTS:
            pushCompConstants();
            break;
        default:
            DE_ASSERT(false);
            break;
        }
    }

    {
        const auto srcStages = (VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        const auto barrier   = makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
        cmdPipelineMemoryBarrier(ctx.vkd, cmdBuffer, srcStages, VK_PIPELINE_STAGE_HOST_BIT, &barrier);
    }

    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    // Check both counters.
    const auto readCounter = [&](const BufferWithMemory &buffer)
    {
        auto &alloc = buffer.getAllocation();
        invalidateAlloc(ctx.vkd, ctx.device, alloc);

        uint32_t counter = 0u;
        std::memcpy(&counter, alloc.getHostPtr(), sizeof(counter));
        return counter;
    };

    const auto traceCount    = params->countCmds(Cmd::TRACE);
    const auto dispatchCount = params->countCmds(Cmd::DISPATCH);
    auto &log                = context.getTestContext().getLog();

    const bool rtOk   = checkCounter(log, "ray tracing", readCounter(*rtCounterBuffer), traceCount, 0u);
    const bool compOk = checkCounter(log, "compute", readCounter(*compCounterBuffer), 0u, dispatchCount);

    if (!rtOk || !compOk)
        TCU_FAIL("Unexpected counter values; check log for details --");

    return tcu::TestStatus::pass("Pass");
}

// Command sequences. They are written with compute shader objects, which are replaced with compute pipelines when
// generating the pipeline variants.
struct SequenceTemplate
{
    std::vector<Cmd> sequence;
    bool shaderObjectsOnly; // Mixes compute pipelines and shader objects explicitly.
};

std::vector<SequenceTemplate> getSequenceTemplates()
{
    const auto rtpipe   = Cmd::BIND_RT_PIPELINE;
    const auto comppipe = Cmd::BIND_COMPUTE_PIPELINE;
    const auto compso   = Cmd::BIND_COMPUTE_SHADER_OBJECT;
    const auto trace    = Cmd::TRACE;
    const auto disp     = Cmd::DISPATCH;
    const auto barrier  = Cmd::BARRIER;
    const auto fill     = Cmd::FILL_BUFFER;
    const auto copy     = Cmd::COPY_BUFFER;
    const auto rtdesc   = Cmd::SET_RT_DESCRIPTORS;
    const auto compdesc = Cmd::SET_COMPUTE_DESCRIPTORS;
    const auto rtpc     = Cmd::PUSH_RT_CONSTANTS;
    const auto comppc   = Cmd::PUSH_COMPUTE_CONSTANTS;

    return std::vector<SequenceTemplate>{
        // Ray tracing work after binding compute state.
        {{rtpipe, trace, compso, trace}, false},
        {{rtpipe, trace, compso, disp, trace}, false},

        // Commands that drivers may implement with internal compute shaders, between traces. With and without binding
        // the same ray tracing pipeline again.
        {{compso, rtpipe, trace, barrier, rtpipe, trace}, false},
        {{compso, rtpipe, trace, fill, rtpipe, trace}, false},
        {{compso, rtpipe, trace, copy, rtpipe, trace}, false},
        {{compso, rtpipe, trace, barrier, trace}, false},
        {{compso, rtpipe, trace, fill, trace}, false},
        {{compso, rtpipe, trace, copy, trace}, false},

        // Compute work after ray tracing work.
        {{compso, disp, rtpipe, trace, disp}, false},
        {{compso, rtpipe, trace, compso, disp}, false},

        // State commands for one bind point between work on the other one.
        {{compso, rtpipe, trace, compdesc, trace}, false},
        {{compso, rtpipe, trace, comppc, trace}, false},
        {{compso, disp, rtdesc, disp}, false},
        {{compso, disp, rtpc, disp}, false},

        // Compute pipelines and shader objects mixed with ray tracing work.
        {{comppipe, disp, compso, disp, rtpipe, trace, comppipe, disp, trace}, true},
    };
}

void createChildren(tcu::TestCaseGroup *group, ComputeType computeType)
{
    const bool useShaderObjects = (computeType == ComputeType::SHADER_OBJECT);

    for (const auto &seqTemplate : getSequenceTemplates())
    {
        if (seqTemplate.shaderObjectsOnly && !useShaderObjects)
            continue;

        std::vector<Cmd> sequence = seqTemplate.sequence;
        if (!useShaderObjects)
            std::replace(sequence.begin(), sequence.end(), Cmd::BIND_COMPUTE_SHADER_OBJECT, Cmd::BIND_COMPUTE_PIPELINE);

        // The trace type and the ray tracing shaders only matter for sequences that trace rays.
        const bool hasTraces = (std::find(sequence.begin(), sequence.end(), Cmd::TRACE) != sequence.end());

        for (const auto traceType : {TraceType::DIRECT, TraceType::INDIRECT})
            for (const auto descriptorMode : {DescriptorMode::SETS, DescriptorMode::BUFFER})
                for (const auto rtShaders : {RTShaders::RAYGEN_ONLY, RTShaders::WITH_AS})
                {
                    if (!hasTraces && (traceType != TraceType::DIRECT || rtShaders != RTShaders::RAYGEN_ONLY))
                        continue;

                    const auto params =
                        std::make_shared<const TestParams>(TestParams{sequence, traceType, descriptorMode, rtShaders});
                    addFunctionCaseWithPrograms(group, params->getTestName(), checkSupport, initPrograms, testFunction,
                                                params);
                }
    }
}

} // namespace

tcu::TestCaseGroup *createTests(tcu::TestContext &testCtx, const std::string &groupName, ComputeType computeType)
{
    return createTestGroup2(testCtx, groupName,
                            [computeType](tcu::TestCaseGroup *group) { createChildren(group, computeType); });
}

#endif // CTS_USES_VULKANSC

} // namespace ComputeRayTracingMix
} // namespace vkt
