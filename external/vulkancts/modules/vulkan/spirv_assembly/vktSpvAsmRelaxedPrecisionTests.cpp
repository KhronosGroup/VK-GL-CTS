/*-------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2026 Google LLC.
 * Copyright (c) 2026 LunarG, Inc.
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
 * \brief SPIR-V tests with RelaxedPrecision operands
 *//*--------------------------------------------------------------------*/

#include "vktSpvAsmRelaxedPrecisionTests.hpp"
#include "vktTestCase.hpp"

#include "vkBarrierUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkBuilderUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkMemUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkPrograms.hpp"
#include "vkRefUtil.hpp"
#include "vkTypeUtil.hpp"

#include "tcuTestLog.hpp"
#include "tcuVector.hpp"

#include <cstring>
#include <memory>
#include <string>

namespace vkt
{
namespace SpirVAssembly
{

using namespace vk;

namespace
{

class RelaxedPrecisionAtomicOrTestInstance : public TestInstance
{
public:
    RelaxedPrecisionAtomicOrTestInstance(Context &context) : TestInstance(context)
    {
    }

    tcu::TestStatus iterate() override;
};

tcu::TestStatus RelaxedPrecisionAtomicOrTestInstance::iterate()
{
    const auto &vkd    = m_context.getDeviceInterface();
    const auto device  = m_context.getDevice();
    const auto qfIndex = m_context.getUniversalQueueFamilyIndex();
    const auto queue   = m_context.getUniversalQueue();
    auto &alloc        = m_context.getDefaultAllocator();
    auto &log          = m_context.getTestContext().getLog();

    constexpr uint32_t invocationCount          = 6u;
    const uint32_t inputValues[invocationCount] = {0x8000u, 0x0100u, 0x0058u, 0x0001u, 0u, 0u};
    const uint32_t expectedValue                = 0x8159u;

    const uint32_t stride       = 4u;
    const uint32_t outputOffset = 384u * stride;
    const uint32_t groupOffset  = 2u * outputOffset;
    const auto bufferSize       = static_cast<VkDeviceSize>((groupOffset + 64u * stride) * sizeof(uint32_t));

    BufferWithMemory buffer(vkd, device, alloc, makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
                            MemoryRequirement::HostVisible);
    auto &bufferAlloc     = buffer.getAllocation();
    const auto bufferData = static_cast<uint32_t *>(bufferAlloc.getHostPtr());
    std::memset(bufferData, 0, static_cast<std::size_t>(bufferSize));
    for (uint32_t i = 0u; i < invocationCount; ++i)
        bufferData[i * stride] = inputValues[i];
    flushAlloc(vkd, device, bufferAlloc);

    const auto descriptorSetLayout =
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
            .build(vkd, device);
    const auto descriptorPool = DescriptorPoolBuilder()
                                    .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
                                    .build(vkd, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
    const auto descriptorSet  = makeDescriptorSet(vkd, device, *descriptorPool, *descriptorSetLayout);
    const auto descriptorInfo = makeDescriptorBufferInfo(*buffer, 0u, bufferSize);
    DescriptorSetUpdateBuilder()
        .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &descriptorInfo)
        .update(vkd, device);

    const auto pcSize         = static_cast<uint32_t>(sizeof(tcu::UVec4));
    const auto pcRange        = makePushConstantRange(VK_SHADER_STAGE_COMPUTE_BIT, 0u, pcSize);
    const auto pipelineLayout = makePipelineLayout(vkd, device, *descriptorSetLayout, &pcRange);
    const auto shaderModule   = createShaderModule(vkd, device, m_context.getBinaryCollection().get("comp"));
    const auto pipeline       = makeComputePipeline(vkd, device, *pipelineLayout, *shaderModule);

    CommandPoolWithBuffer cmd(vkd, device, qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    beginCommandBuffer(vkd, cmdBuffer);
    vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
    vkd.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipelineLayout, 0u, 1u, &descriptorSet.get(),
                              0u, nullptr);
    vkd.cmdDispatch(cmdBuffer, 1u, 1u, 1u);
    const auto barrier = makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
    cmdPipelineMemoryBarrier(vkd, cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             &barrier);
    endCommandBuffer(vkd, cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, cmdBuffer);

    invalidateAlloc(vkd, device, bufferAlloc);

    const auto result = bufferData[groupOffset];
    if (result != expectedValue)
    {
        log << tcu::TestLog::Message << "Expected result " << expectedValue << " but was " << result
            << tcu::TestLog::EndMessage;
        return tcu::TestStatus::fail("Fail");
    }

    for (uint32_t i = 0u; i < invocationCount; ++i)
    {
        const auto returnValue = bufferData[outputOffset + i * stride];
        if ((returnValue & ~expectedValue) != 0u)
        {
            log << tcu::TestLog::Message << "Expected invocation " << i << " to return only bits of " << expectedValue
                << " but was " << returnValue << tcu::TestLog::EndMessage;
            return tcu::TestStatus::fail("Fail");
        }
    }

    return tcu::TestStatus::pass("Pass");
}

class RelaxedPrecisionAtomicOrTestCase : public TestCase
{
public:
    RelaxedPrecisionAtomicOrTestCase(tcu::TestContext &testCtx, const std::string &name) : TestCase(testCtx, name)
    {
    }

    void checkSupport(Context &context) const override
    {
        context.requireDeviceFunctionality("VK_KHR_spirv_1_4");
        context.requireDeviceFunctionality("VK_KHR_shader_non_semantic_info");
    }

    void initPrograms(SourceCollections &programCollection) const override;

    TestInstance *createInstance(Context &context) const override
    {
        return new RelaxedPrecisionAtomicOrTestInstance(context);
    }
};

void RelaxedPrecisionAtomicOrTestCase::initPrograms(SourceCollections &programCollection) const
{
    const char *comp = R"(
               OpCapability Shader
               OpExtension "SPV_KHR_non_semantic_info"
          %2 = OpExtInstImport "GLSL.std.450"
          %1 = OpExtInstImport "NonSemantic.ANGLE"
               OpMemoryModel Logical GLSL450
               OpEntryPoint GLCompute %3 "main" %78 %81 %89 %98 %117
               OpExecutionMode %3 LocalSize 3 2 1
               OpSource GLSL 450
               OpDecorate %74 ArrayStride 16
               OpDecorate %76 ArrayStride 16
               OpMemberDecorate %72 0 Offset 0
               OpMemberDecorate %72 1 Offset 6144
               OpMemberDecorate %72 2 Offset 12288
               OpMemberDecorate %72 0 RelaxedPrecision
               OpMemberDecorate %72 1 RelaxedPrecision
               OpMemberDecorate %72 2 Coherent
               OpMemberDecorate %72 2 RelaxedPrecision
               OpDecorate %72 Block
               OpDecorate %78 Aliased
               OpDecorate %78 DescriptorSet 0
               OpDecorate %78 Binding 0
               OpMemberDecorate %47 0 Offset 0
               OpDecorate %47 Block
               OpDecorate %89 BuiltIn NumWorkgroups
               OpDecorate %98 BuiltIn WorkgroupId
               OpDecorate %117 BuiltIn LocalInvocationIndex
               OpDecorate %128 RelaxedPrecision
          %4 = OpTypeVoid
          %5 = OpTypeFloat 32
          %6 = OpTypeVector %5 2
          %9 = OpTypeMatrix %6 2
          %7 = OpTypeVector %5 3
         %10 = OpTypeMatrix %7 3
          %8 = OpTypeVector %5 4
         %11 = OpTypeMatrix %8 4
         %15 = OpTypeInt 32 0
         %12 = OpTypeInt 32 1
         %13 = OpTypeVector %12 2
         %14 = OpTypeVector %12 4
         %16 = OpConstant %12 0
         %17 = OpConstant %12 1
         %18 = OpConstant %12 2
         %19 = OpConstant %12 3
         %20 = OpConstant %12 4
         %21 = OpConstant %12 5
         %22 = OpConstant %12 6
         %23 = OpConstant %12 7
         %24 = OpConstant %5 2
         %25 = OpConstantNull %8
         %26 = OpConstantNull %14
         %73 = OpConstant %15 384
         %74 = OpTypeArray %15 %73
         %75 = OpConstant %15 64
         %76 = OpTypeArray %15 %75
         %72 = OpTypeStruct %74 %74 %76
         %79 = OpTypeVector %15 4
         %47 = OpTypeStruct %79
         %84 = OpConstant %15 6
         %87 = OpTypeVector %15 3
         %90 = OpConstant %15 0
         %94 = OpConstant %15 1
         %99 = OpConstant %15 2
         %77 = OpTypePointer StorageBuffer %72
         %80 = OpTypePointer PushConstant %47
         %85 = OpTypePointer Function %15
         %88 = OpTypePointer Input %87
         %91 = OpTypePointer Input %15
        %125 = OpTypePointer StorageBuffer %15
         %82 = OpTypeFunction %4
         %78 = OpVariable %77 StorageBuffer
         %81 = OpVariable %80 PushConstant
         %89 = OpVariable %88 Input
         %98 = OpVariable %88 Input
        %117 = OpVariable %91 Input
        %131 = OpExtInst %4 %1 0
          %3 = OpFunction %4 None %82
         %83 = OpLabel
         %86 = OpVariable %85 Function %84
        %112 = OpVariable %85 Function
        %116 = OpVariable %85 Function
        %121 = OpVariable %85 Function
         %92 = OpAccessChain %91 %89 %90
         %93 = OpLoad %15 %92
         %95 = OpAccessChain %91 %89 %94
         %96 = OpLoad %15 %95
         %97 = OpIMul %15 %93 %96
        %100 = OpAccessChain %91 %98 %99
        %101 = OpLoad %15 %100
        %102 = OpIMul %15 %97 %101
        %103 = OpAccessChain %91 %89 %90
        %104 = OpLoad %15 %103
        %105 = OpAccessChain %91 %98 %94
        %106 = OpLoad %15 %105
        %107 = OpIMul %15 %104 %106
        %108 = OpIAdd %15 %102 %107
        %109 = OpAccessChain %91 %98 %90
        %110 = OpLoad %15 %109
        %111 = OpIAdd %15 %108 %110
               OpStore %112 %111
        %113 = OpLoad %15 %86
        %114 = OpLoad %15 %112
        %115 = OpIMul %15 %113 %114
               OpStore %116 %115
        %118 = OpLoad %15 %116
        %119 = OpLoad %15 %117
        %120 = OpIAdd %15 %118 %119
               OpStore %121 %120
        %122 = OpLoad %15 %121
        %123 = OpLoad %15 %112
        %124 = OpLoad %15 %121
        %126 = OpAccessChain %125 %78 %99 %123
        %127 = OpAccessChain %125 %78 %90 %124
        %128 = OpLoad %15 %127
        %129 = OpAtomicOr %15 %126 %94 %90 %128
        %130 = OpAccessChain %125 %78 %94 %122
               OpStore %130 %129
               OpReturn
               OpFunctionEnd
)";

    programCollection.spirvAsmSources.add("comp")
        << comp << SpirVAsmBuildOptions(programCollection.usedVulkanVersion, SPIRV_VERSION_1_4, true);
}

} // namespace

tcu::TestCaseGroup *createRelaxedPrecisionGroup(tcu::TestContext &testCtx)
{
    de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "relaxed_precision"));
    group->addChild(new RelaxedPrecisionAtomicOrTestCase(testCtx, "atomic_or_uint_bit15"));
    return group.release();
}

} // namespace SpirVAssembly
} // namespace vkt
