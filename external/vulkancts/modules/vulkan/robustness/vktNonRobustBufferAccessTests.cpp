/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2019 Google LLC
 * Copyright (c) 2019 The Khronos Group Inc.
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
 * \brief Tests for non robust oob buffer access in unexecuted shder code
 *        paths.
 *//*--------------------------------------------------------------------*/

#include "vktNonRobustBufferAccessTests.hpp"
#include "amber/vktAmberTestCase.hpp"
#include "vktTestCaseUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkBuilderUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkTypeUtil.hpp"
#include "tcuImageCompare.hpp"
#include "deMemory.h"

#include <cstddef>
#include <vector>
#include <utility>
#include <string>

namespace vkt
{
namespace robustness
{
using namespace cts_amber;

#ifndef CTS_USES_VULKANSC
namespace
{
using namespace vk;

// Far beyond the storage buffer block (remap[16] plus positions[16]): 0x0F000000 * 16 bytes is ~3.75 GB
// past the allocation, so detection relies on a speculative load for an unreferenced vertex index either
// faulting or reading unmapped memory. A driver that bounds-checks SSBO loads regardless of
// robustBufferAccess, or happens to have that address mapped, will pass even if it speculates.
constexpr uint32_t kOobIndex = 0x0F000000u;

struct UnreferencedVertexBufferData
{
    uint32_t remap[16];
    tcu::Vec4 positions[16];
    uint32_t indices[6];
};
static_assert(offsetof(UnreferencedVertexBufferData, positions) == 64, "std430 layout mismatch");

void checkUnreferencedVertexIndexSupport(Context &context)
{
    if (context.getDeviceFeatures().robustBufferAccess)
        TCU_THROW(NotSupportedError, "robustBufferAccess is enabled on the default device");
}

void initUnreferencedVertexIndexPrograms(SourceCollections &dst)
{
    dst.glslSources.add("vert") << glu::VertexSource("#version 450\n"
                                                     "layout(std430, set = 0, binding = 0) readonly buffer B\n"
                                                     "{\n"
                                                     "    uint remap[16];\n"
                                                     "    vec4 positions[16];\n"
                                                     "};\n"
                                                     "void main()\n"
                                                     "{\n"
                                                     "    gl_Position = positions[remap[gl_VertexIndex]];\n"
                                                     "}\n");

    dst.glslSources.add("frag") << glu::FragmentSource("#version 450\n"
                                                       "layout(location = 0) out vec4 outColor;\n"
                                                       "void main()\n"
                                                       "{\n"
                                                       "    outColor = vec4(0.0, 1.0, 0.0, 1.0);\n"
                                                       "}\n");
}

tcu::TestStatus unreferencedVertexIndexTest(Context &context)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();
    Allocator &alloc          = context.getDefaultAllocator();
    const VkQueue queue       = context.getUniversalQueue();
    const uint32_t qfIndex    = context.getUniversalQueueFamilyIndex();

    const tcu::IVec3 fbExtent(16, 16, 1);
    const VkExtent3D vkExtent = makeExtent3D(fbExtent);
    const VkFormat fbFormat   = VK_FORMAT_R8G8B8A8_UNORM;
    const tcu::Vec4 clearColor(1.0f, 0.0f, 0.0f, 1.0f);
    const tcu::Vec4 expectedColor(0.0f, 1.0f, 0.0f, 1.0f);

    const VkDeviceSize bufferSize        = static_cast<VkDeviceSize>(sizeof(UnreferencedVertexBufferData));
    const VkBufferUsageFlags bufferUsage = (VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    BufferWithMemory buffer(vk, device, alloc, makeBufferCreateInfo(bufferSize, bufferUsage),
                            MemoryRequirement::HostVisible);

    void *hostPtr = buffer.getAllocation().getHostPtr();
    memset(hostPtr, 0, sizeof(UnreferencedVertexBufferData));
    auto *data = static_cast<UnreferencedVertexBufferData *>(hostPtr);
    for (uint32_t i = 0u; i < 16u; ++i)
        data->remap[i] = kOobIndex;

    const uint32_t refIndices[4]     = {1u, 2u, 3u, 9u};
    const tcu::Vec4 quadPositions[4] = {
        tcu::Vec4(-1.0f, -1.0f, 0.0f, 1.0f),
        tcu::Vec4(1.0f, -1.0f, 0.0f, 1.0f),
        tcu::Vec4(-1.0f, 1.0f, 0.0f, 1.0f),
        tcu::Vec4(1.0f, 1.0f, 0.0f, 1.0f),
    };
    for (uint32_t i = 0u; i < 4u; ++i)
    {
        data->remap[refIndices[i]]     = refIndices[i];
        data->positions[refIndices[i]] = quadPositions[i];
    }

    // References 1, 2, 3 (in 4-aligned group 0..3) and 9 (in 4-aligned group 8..11), leaving 0 and 8, 10, 11 unreferenced.
    const uint32_t drawIndices[6] = {1u, 2u, 3u, 2u, 9u, 3u};
    memcpy(data->indices, drawIndices, sizeof(drawIndices));
    flushAlloc(vk, device, buffer.getAllocation());

    const auto setLayout = DescriptorSetLayoutBuilder()
                               .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_VERTEX_BIT)
                               .build(vk, device);
    const auto descPool = DescriptorPoolBuilder()
                              .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
                              .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
    const auto descSet          = makeDescriptorSet(vk, device, *descPool, *setLayout);
    const VkDeviceSize ssboSize = static_cast<VkDeviceSize>(offsetof(UnreferencedVertexBufferData, indices));
    const auto bufferInfo       = makeDescriptorBufferInfo(buffer.get(), 0ull, ssboSize);
    DescriptorSetUpdateBuilder()
        .writeSingle(*descSet, DescriptorSetUpdateBuilder::Location::binding(0u), VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                     &bufferInfo)
        .update(vk, device);

    const auto pipelineLayout = makePipelineLayout(vk, device, *setLayout);

    ImageWithBuffer colorBuffer(vk, device, alloc, vkExtent, fbFormat,
                                (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT),
                                VK_IMAGE_TYPE_2D);
    const auto renderPass = makeRenderPass(vk, device, fbFormat);
    const auto framebuffer =
        makeFramebuffer(vk, device, *renderPass, colorBuffer.getImageView(), vkExtent.width, vkExtent.height);

    const auto &binaries  = context.getBinaryCollection();
    const auto vertModule = createShaderModule(vk, device, binaries.get("vert"));
    const auto fragModule = createShaderModule(vk, device, binaries.get("frag"));
    const std::vector<VkViewport> viewports(1u, makeViewport(fbExtent));
    const std::vector<VkRect2D> scissors(1u, makeRect2D(fbExtent));
    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();
    const auto pipeline = makeGraphicsPipeline(vk, device, *pipelineLayout, *vertModule, VK_NULL_HANDLE, VK_NULL_HANDLE,
                                               VK_NULL_HANDLE, *fragModule, *renderPass, viewports, scissors,
                                               VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0u, 0u, &vertexInputState);

    const CommandPoolWithBuffer cmd(vk, device, qfIndex);
    const VkCommandBuffer cmdBuffer = *cmd.cmdBuffer;

    beginCommandBuffer(vk, cmdBuffer);
    beginRenderPass(vk, cmdBuffer, *renderPass, *framebuffer, makeRect2D(fbExtent), clearColor);
    vk.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);
    vk.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipelineLayout, 0u, 1u, &descSet.get(), 0u,
                             nullptr);
    vk.cmdBindIndexBuffer(cmdBuffer, buffer.get(),
                          static_cast<VkDeviceSize>(offsetof(UnreferencedVertexBufferData, indices)),
                          VK_INDEX_TYPE_UINT32);
    vk.cmdDrawIndexed(cmdBuffer, 6u, 1u, 0u, 0, 0u);
    endRenderPass(vk, cmdBuffer);
    copyImageToBuffer(vk, cmdBuffer, colorBuffer.getImage(), colorBuffer.getBuffer(), fbExtent.swizzle(0, 1));
    endCommandBuffer(vk, cmdBuffer);
    submitCommandsAndWait(vk, device, queue, cmdBuffer);

    invalidateAlloc(vk, device, colorBuffer.getBufferAllocation());
    const tcu::ConstPixelBufferAccess result(mapVkFormat(fbFormat), fbExtent,
                                             colorBuffer.getBufferAllocation().getHostPtr());
    const tcu::Vec4 threshold(0.02f, 0.02f, 0.02f, 0.02f);

    if (!tcu::floatThresholdCompare(context.getTestContext().getLog(), "Result", "Image comparison result",
                                    expectedColor, result, threshold, tcu::COMPARE_LOG_ON_ERROR))
        TCU_FAIL("Image threshold comparison failed");

    return tcu::TestStatus::pass("Pass");
}

} // namespace
#endif // CTS_USES_VULKANSC

tcu::TestCaseGroup *createNonRobustBufferAccessTests(tcu::TestContext &testCtx)
{
    static const std::string kGroupName = "non_robust_buffer_access";
    static const std::vector<std::pair<std::string, std::string>> nonRobustBufferAccessTests = {
        {"unexecuted_oob_underflow",
         "Test for correct handling of buffer access index underflow in unexecuted shader code paths"},
        {"unexecuted_oob_overflow",
         "Test for correct handling of buffer access index overflow in unexecuted shader code paths"},
        {"unexecuted_oob_uniform_index",
         "Test that a dynamically uniform out of bounds buffer load in an unexecuted branch is not performed"}};

    de::MovePtr<tcu::TestCaseGroup> group{new tcu::TestCaseGroup{testCtx, kGroupName.c_str()}};
#ifndef CTS_USES_VULKANSC
    for (const auto &test : nonRobustBufferAccessTests)
    {
        group->addChild(createAmberTestCase(testCtx, test.first.c_str(), test.second.c_str(), kGroupName.c_str(),
                                            test.first + ".amber"));
    }
    addFunctionCaseWithPrograms(group.get(), "unreferenced_vertex_index", checkUnreferencedVertexIndexSupport,
                                initUnreferencedVertexIndexPrograms, unreferencedVertexIndexTest);
#endif

    return group.release();
}

} // namespace robustness
} // namespace vkt
