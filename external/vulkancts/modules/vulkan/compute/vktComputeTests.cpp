/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2016 The Khronos Group Inc.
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
 * \brief Compute Shader Tests
 *//*--------------------------------------------------------------------*/

#include "vktComputeTests.hpp"
#include "vktComputeBasicComputeShaderTests.hpp"
#include "vktComputeCooperativeMatrixTests.hpp"
#include "vktComputeIndirectComputeDispatchTests.hpp"
#include "vktComputeShaderBuiltinVarTests.hpp"
#include "vktComputeZeroInitializeWorkgroupMemoryTests.hpp"
#ifndef CTS_USES_VULKANSC
#include "vktComputeWorkgroupMemoryExplicitLayoutTests.hpp"
#include "vktAmberTestCase.hpp"
#endif // CTS_USES_VULKANSC
#include "vktTestGroupUtil.hpp"
#include "vkComputePipelineConstructionUtil.hpp"

#include <array>

namespace vkt
{
namespace compute
{

using namespace vk;

namespace
{

#ifndef CTS_USES_VULKANSC
// Shared array elements written in divergent control flow, some of them by other invocations, and read back after a
// barrier. The amber files describe each shader. Amber cannot use shader objects.
void addSharedMemoryDivergentWritesTests(tcu::TestCaseGroup *group)
{
    const std::array<const char *, 8> shapes{
        "neighbor_then_own", "own_then_neighbor", "read_xor",     "wrap", "nested",
        "const_index_near",  "const_index_far",   "vec2_partial",
    };

    for (const auto shape : shapes)
    {
        addTestGroup2(group, shape,
                      [shape](tcu::TestCaseGroup *shapeGroup)
                      {
                          const std::array<uint32_t, 4> workgroupSizes{16u, 32u, 64u, 128u};
                          const auto category = std::string("compute/shared_memory_divergent_writes/") + shape;

                          for (const auto size : workgroupSizes)
                          {
                              const auto name = "workgroup_size_" + std::to_string(size);
                              shapeGroup->addChild(cts_amber::createAmberTestCase(
                                  shapeGroup->getTestContext(), name.c_str(), category.c_str(), name + ".amber"));
                          }
                      });
    }
}
#endif // CTS_USES_VULKANSC

void createChildren(tcu::TestCaseGroup *computeTests, ComputePipelineConstructionType computePipelineConstructionType)
{
    tcu::TestContext &testCtx = computeTests->getTestContext();

    computeTests->addChild(createBasicComputeShaderTests(testCtx, computePipelineConstructionType));
    computeTests->addChild(create64bIndexingComputeShaderTests(testCtx, computePipelineConstructionType));
    computeTests->addChild(createBasicDeviceGroupComputeShaderTests(testCtx, computePipelineConstructionType));
#ifndef CTS_USES_VULKANSC
    computeTests->addChild(createCooperativeMatrixTests(testCtx, computePipelineConstructionType));
#endif
    computeTests->addChild(createIndirectComputeDispatchTests(testCtx, computePipelineConstructionType));
    computeTests->addChild(createComputeShaderBuiltinVarTests(testCtx, computePipelineConstructionType));
    computeTests->addChild(createZeroInitializeWorkgroupMemoryTests(testCtx, computePipelineConstructionType));
#ifndef CTS_USES_VULKANSC
    computeTests->addChild(createWorkgroupMemoryExplicitLayoutTests(testCtx, computePipelineConstructionType));

    if (!isComputePipelineConstructionTypeShaderObject(computePipelineConstructionType))
        addTestGroup2(computeTests, "shared_memory_divergent_writes", addSharedMemoryDivergentWritesTests);
#endif // CTS_USES_VULKANSC
}

} // namespace

tcu::TestCaseGroup *createTests(tcu::TestContext &testCtx, const std::string &name)
{
    de::MovePtr<tcu::TestCaseGroup> pipelineGroup(
        createTestGroup(testCtx, "pipeline", createChildren, COMPUTE_PIPELINE_CONSTRUCTION_TYPE_PIPELINE));
#ifndef CTS_USES_VULKANSC
    de::MovePtr<tcu::TestCaseGroup> shaderObjectSpirvGroup(createTestGroup(
        testCtx, "shader_object_spirv", createChildren, COMPUTE_PIPELINE_CONSTRUCTION_TYPE_SHADER_OBJECT_SPIRV));
    de::MovePtr<tcu::TestCaseGroup> shaderObjectBinaryGroup(createTestGroup(
        testCtx, "shader_object_binary", createChildren, COMPUTE_PIPELINE_CONSTRUCTION_TYPE_SHADER_OBJECT_BINARY));
#endif

    de::MovePtr<tcu::TestCaseGroup> mainGroup(new tcu::TestCaseGroup(testCtx, name.c_str()));
    mainGroup->addChild(pipelineGroup.release());
#ifndef CTS_USES_VULKANSC
    mainGroup->addChild(shaderObjectSpirvGroup.release());
    mainGroup->addChild(shaderObjectBinaryGroup.release());
#endif
    return mainGroup.release();
}

} // namespace compute
} // namespace vkt
