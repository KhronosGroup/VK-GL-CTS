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
 * \brief Conditional Rendering Tests With 8-bit Indices
 *//*--------------------------------------------------------------------*/

#include "vktConditionalIndexTypeUint8Tests.hpp"

#include "vktTestCase.hpp"
#include "vktTestCaseUtil.hpp"
#include "vktTestGroupUtil.hpp"

#include "vkBarrierUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkCmdUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkTypeUtil.hpp"

#include "tcuImageCompare.hpp"
#include "tcuTestLog.hpp"

#include "deRandom.hpp"
#include "deString.h"

#include <array>
#include <cstring>
#include <memory>
#include <numeric>
#include <sstream>
#include <vector>

namespace vkt
{
namespace conditional
{

namespace
{

using namespace vk;

// TEST MECHANISM:
//
// The general idea is binding an 8-bit index buffer and placing only the first draw after the bind inside a conditional
// rendering block, which may discard it. A later draw outside the block reuses the same binding and must work normally.
//
// Reason: implementations that do not support 8-bit indices natively may emulate them with extra work tied to the first
// indexed draw after a bind, like converting the index buffer to a wider type with an internal copy or dispatch. If
// conditional rendering also discards that extra work, while the implementation considers it done, later draws using
// the same binding read stale indices.
//
// - 64x4 framebuffer. Rows 0 to 2 are covered by draws 0 to 2, one point per pixel. Row 3 is reserved for "poison"
//   vertices that should never be drawn.
// - A pseudorandom permutation of [0, 255] is split in 4 chunks of 64 indices. Index buffer A contains chunks 0 and 1,
//   and index buffer B contains chunks 2 and 3, so every chunk uses a different set of index values.
// - The command sequence is:
//       vkCmdBindIndexBuffer(A, 0, UINT8);
//       draw 0: indices from A's second chunk (firstIndex = 64), vertexOffset = 0 * 256.
//       vkCmdBeginConditionalRenderingEXT(...);
//       vkCmdBindIndexBuffer(B, 0, UINT8);   // Inside the conditional rendering block on purpose.
//       draw 1: indices from B's second chunk (firstIndex = 64), vertexOffset = 1 * 256.
//       vkCmdEndConditionalRenderingEXT(...);
//       draw 2: indices from B's second chunk (firstIndex = 64), vertexOffset = 2 * 256.
//   - Both buffers are bound with a zero offset, and the 3 draws use the same firstIndex and indexCount, so they read
//     the same index positions (64 to 127). If an emulating implementation converts the indices into a single internal
//     buffer, and only the positions used by each draw, draw 0 leaves A's converted chunk there. If the conversion for B
//     is skipped together with draw 1, draw 2 reads A's values, which select poison vertices. Draw 2 reading the same
//     positions as draw 1 also matters for implementations that remember which positions of the bound buffer were
//     already converted: a different range in draw 2 would be converted again, hiding the problem.
//   - B's first chunk is not used by any draw, but keeps index values different from every used chunk, so reading it by
//     mistake also selects poison vertices.
// - Each draw has its own 256-vertex region in the vertex buffer. If draw d uses chunk C, vertex[d * 256 + C[i]] is
//   placed at pixel (i, d). The rest of the vertices are poison vertices placed in row 3. Reading indices from the wrong
//   chunk or buffer (e.g. stale indices from A in draw 2) draws poison vertices and leaves pixels uncovered.
// - Each vertex also stores the expected gl_VertexIndex value, and the vertex shader checks it:
//       color = ((gl_VertexIndex == int(inPos.z)) ? blue : red);
// - The expected image has rows 0 and 2 in blue, row 1 in blue or black (clear color) depending on the condition, and
//   row 3 in black.
// - Variants:
//   - Draw type, used by the 3 draws: vkCmdDrawIndexed, vkCmdDrawIndexedIndirect or vkCmdDrawIndexedIndirectCount. The
//     count variant uses a count of 1, followed by 2 poison commands, and a maxDrawCount that includes them. Poison
//     commands draw the vertices in a final region with only poison vertices.
//   - Skipped or executed: the condition makes conditional rendering discard draw 1 or not.
//   - Normal or inverted condition. The non-zero condition value is 0x100, which has a zero lowest byte.
//   - Primary or secondary: the whole sequence, including the conditional rendering block, is recorded in the primary
//     command buffer or in a secondary command buffer executed inside the render pass.
//   - Inherited re-execution: with inherited conditional rendering, the condition covers whole secondary command
//     buffers, so the sequence above cannot be recorded in one of them. Instead, a secondary command buffer with the
//     bind of B and draw 2 is executed twice: first with conditional rendering discarding it, then with no conditional
//     rendering active. The second execution must not reuse stale state from the first one (e.g. if the implementation
//     considers the conversion done after the first execution). Draw 1 is not used, and conditional rendering is
//     active around a whole render pass instance, so the primary command buffer only needs to execute secondaries
//     inside render pass instances:
//       render pass 1: execute secondary 1 (bind A, draw 0)
//       vkCmdBeginConditionalRenderingEXT(...); // Discards the draws.
//       render pass 2: execute secondary 2 (bind B, draw 2)
//       vkCmdEndConditionalRenderingEXT(...);
//       render pass 3: execute secondary 2 again
//     Discarding draws in secondaries with inherited conditional rendering is already covered by other tests, and
//     draw 2 covers the same pixels in both executions, so only the second execution is checked.

constexpr uint32_t kChunkSize       = 64u; // Indices per chunk and draw.
constexpr uint32_t kChunksPerBuffer = 2u;
constexpr uint32_t kIndexBuffers    = 2u;
constexpr uint32_t kRegionVertices  = 256u; // Vertices addressable with 8-bit indices.
constexpr uint32_t kDrawCount       = 3u;
constexpr uint32_t kConditionalDraw = 1u; // Draw inside the conditional rendering block.
constexpr uint32_t kPoisonRow       = kDrawCount;
constexpr uint32_t kWidth           = kChunkSize;
constexpr uint32_t kHeight          = kPoisonRow + 1u;
constexpr uint32_t kPoisonCommands  = 2u;     // Extra indirect commands per draw for the count variant.
constexpr uint32_t kConditionValue  = 0x100u; // Non-zero, with a zero lowest byte.

static_assert(kIndexBuffers * kChunksPerBuffer * kChunkSize == kRegionVertices, "Chunks must use all 8-bit values");

enum class DrawType
{
    DIRECT = 0,
    INDIRECT,
    INDIRECT_COUNT,
};

enum class RecordMode
{
    PRIMARY = 0,         // The whole sequence in the primary command buffer.
    SECONDARY,           // The whole sequence in a secondary command buffer.
    INHERITED_REEXECUTE, // The same secondary executed twice, with and without inherited conditional rendering.
};

struct Params
{
    DrawType drawType;
    RecordMode recordMode;
    bool expectExecution; // The conditional draw is executed.
    bool inverted;        // Use VK_CONDITIONAL_RENDERING_INVERTED_BIT_EXT.

    uint32_t getConditionValue() const
    {
        return ((expectExecution != inverted) ? kConditionValue : 0u);
    }

    // Note: new members must be added here.
    uint32_t getSeed() const
    {
        uint32_t seed = 1762785091u;
        seed          = seed * 31u + deMemoryHash(&drawType, sizeof(drawType));
        seed          = seed * 31u + deMemoryHash(&recordMode, sizeof(recordMode));
        seed          = seed * 31u + deMemoryHash(&expectExecution, sizeof(expectExecution));
        seed          = seed * 31u + deMemoryHash(&inverted, sizeof(inverted));
        return seed;
    }
};

using ParamsPtr = std::shared_ptr<const Params>;

void checkSupport(Context &context, ParamsPtr params)
{
    if (!context.getIndexTypeUint8Features().indexTypeUint8)
        TCU_THROW(NotSupportedError, "indexTypeUint8 not supported");

    context.requireDeviceFunctionality("VK_EXT_conditional_rendering");

    if (params->recordMode == RecordMode::INHERITED_REEXECUTE &&
        !context.getConditionalRenderingFeaturesEXT().inheritedConditionalRendering)
        TCU_THROW(NotSupportedError, "inheritedConditionalRendering not supported");

    if (params->drawType == DrawType::INDIRECT_COUNT)
        context.requireDeviceFunctionality("VK_KHR_draw_indirect_count");
}

void initPrograms(SourceCollections &programCollection, ParamsPtr)
{
    std::ostringstream vert;
    vert << "#version 460\n"
         << "layout (location=0) in vec4 inPos; // xy: position, z: expected gl_VertexIndex\n"
         << "layout (location=0) flat out vec4 outColor;\n"
         << "void main(void) {\n"
         << "    gl_Position = vec4(inPos.xy, 0.0, 1.0);\n"
         << "    gl_PointSize = 1.0;\n"
         << "    const bool indexOK = (gl_VertexIndex == int(inPos.z));\n"
         << "    outColor = (indexOK ? vec4(0.0, 0.0, 1.0, 1.0) : vec4(1.0, 0.0, 0.0, 1.0));\n"
         << "}\n";
    programCollection.glslSources.add("vert") << glu::VertexSource(vert.str());

    std::ostringstream frag;
    frag << "#version 460\n"
         << "layout (location=0) flat in vec4 inColor;\n"
         << "layout (location=0) out vec4 outColor;\n"
         << "void main(void) {\n"
         << "    outColor = inColor;\n"
         << "}\n";
    programCollection.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

tcu::TestStatus testFunction(Context &context, ParamsPtr params)
{
    const auto ctx = context.getContextCommonData();
    de::Random rng(params->getSeed());

    const tcu::IVec3 extent(static_cast<int>(kWidth), static_cast<int>(kHeight), 1);
    const auto floatExtent = extent.asFloat();
    const auto extentVk    = makeExtent3D(extent);
    const auto colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    const auto colorUsage  = (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);

    ImageWithBuffer colorBuffer(ctx.vkd, ctx.device, ctx.allocator, extentVk, colorFormat, colorUsage,
                                VK_IMAGE_TYPE_2D);

    // Index chunks: a pseudorandom permutation of all 8-bit values, split in chunks.
    std::vector<uint8_t> permutation(kRegionVertices);
    std::iota(permutation.begin(), permutation.end(), uint8_t{0});
    rng.shuffle(permutation.begin(), permutation.end());

    const auto bufferBytes = kChunksPerBuffer * kChunkSize;
    const auto getChunk    = [&permutation](uint32_t bufferIndex, uint32_t chunkSlot)
    { return &permutation.at((bufferIndex * kChunksPerBuffer + chunkSlot) * kChunkSize); };

    struct DrawInfo
    {
        uint32_t bufferIndex; // Bound index buffer.
        uint32_t chunkSlot;   // Chunk in the bound buffer, which is always bound with a zero offset.

        uint32_t getFirstIndex() const
        {
            return chunkSlot * kChunkSize;
        }
    };

    // All draws use the same index positions. See the test mechanism description above.
    const std::array<DrawInfo, kDrawCount> draws{{
        {0u, 1u},
        {1u, 1u},
        {1u, 1u},
    }};

    const auto getVertexOffset = [](uint32_t drawIndex) { return static_cast<int32_t>(drawIndex * kRegionVertices); };

    // Vertex buffer: one region per draw plus a final region with poison vertices only. Each vertex contains its
    // position in xy and the expected gl_VertexIndex in z.
    const auto poisonRegionOffset = kDrawCount * kRegionVertices;
    const auto totalVertices      = poisonRegionOffset + kRegionVertices;

    const auto pixelCenter = [&floatExtent](uint32_t x, uint32_t y, uint32_t vertexIndex)
    {
        return tcu::Vec4((static_cast<float>(x) + 0.5f) / floatExtent.x() * 2.0f - 1.0f,
                         (static_cast<float>(y) + 0.5f) / floatExtent.y() * 2.0f - 1.0f,
                         static_cast<float>(vertexIndex), 0.0f);
    };

    // Start with all vertices as poison, then overwrite the ones selected by each draw.
    std::vector<tcu::Vec4> vertices;
    vertices.reserve(totalVertices);
    for (uint32_t i = 0u; i < totalVertices; ++i)
        vertices.push_back(pixelCenter(i % kWidth, kPoisonRow, i));

    for (uint32_t drawIndex = 0u; drawIndex < kDrawCount; ++drawIndex)
    {
        const auto &draw  = draws.at(drawIndex);
        const auto chunk  = getChunk(draw.bufferIndex, draw.chunkSlot);
        const auto offset = static_cast<uint32_t>(getVertexOffset(drawIndex));

        for (uint32_t i = 0u; i < kChunkSize; ++i)
        {
            const auto vertexIndex   = offset + chunk[i];
            vertices.at(vertexIndex) = pixelCenter(i, drawIndex, vertexIndex);
        }
    }

    // Creates a host-visible buffer with the given contents.
    using HostBufferPtr       = std::unique_ptr<BufferWithMemory>;
    const auto makeHostBuffer = [&ctx](const void *data, size_t size, VkBufferUsageFlags bufferUsage)
    {
        const auto createInfo = makeBufferCreateInfo(static_cast<VkDeviceSize>(size), bufferUsage);
        auto buffer = std::make_unique<BufferWithMemory>(ctx.vkd, ctx.device, ctx.allocator, createInfo, HostIntent::W);
        auto &alloc = buffer->getAllocation();
        std::memcpy(alloc.getHostPtr(), data, size);
        flushAlloc(ctx.vkd, ctx.device, alloc);
        return buffer;
    };

    const auto vertexBuffer =
        makeHostBuffer(de::dataOrNull(vertices), de::dataSize(vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);

    std::vector<HostBufferPtr> indexBuffers;
    indexBuffers.reserve(kIndexBuffers);
    for (uint32_t i = 0u; i < kIndexBuffers; ++i)
        indexBuffers.push_back(makeHostBuffer(getChunk(i, 0u), bufferBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT));

    const auto conditionValue = params->getConditionValue();
    const auto conditionBuffer =
        makeHostBuffer(&conditionValue, sizeof(conditionValue), VK_BUFFER_USAGE_CONDITIONAL_RENDERING_BIT_EXT);

    // Indirect commands, one group per draw, and the draw count for the count variant.
    const bool isIndirect            = (params->drawType != DrawType::DIRECT);
    const bool isCount               = (params->drawType == DrawType::INDIRECT_COUNT);
    const auto cmdsPerDraw           = (isCount ? 1u + kPoisonCommands : 1u);
    const auto indirectStride        = DE_SIZEOF32(VkDrawIndexedIndirectCommand);
    const uint32_t indirectDrawCount = 1u; // drawCount for vkCmdDrawIndexedIndirect and value in the count buffer.

    std::vector<VkDrawIndexedIndirectCommand> indirectCmds;
    indirectCmds.reserve(kDrawCount * cmdsPerDraw);
    for (uint32_t drawIndex = 0u; drawIndex < kDrawCount; ++drawIndex)
    {
        indirectCmds.push_back(VkDrawIndexedIndirectCommand{kChunkSize, 1u, draws.at(drawIndex).getFirstIndex(),
                                                            getVertexOffset(drawIndex), 0u});

        // Poison commands draw from the poison region.
        for (uint32_t i = 1u; i < cmdsPerDraw; ++i)
            indirectCmds.push_back(
                VkDrawIndexedIndirectCommand{kChunkSize, 1u, 0u, static_cast<int32_t>(poisonRegionOffset), 0u});
    }

    HostBufferPtr indirectBuffer;
    HostBufferPtr countBuffer;

    if (isIndirect)
        indirectBuffer = makeHostBuffer(de::dataOrNull(indirectCmds), de::dataSize(indirectCmds),
                                        VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);

    if (isCount)
        countBuffer =
            makeHostBuffer(&indirectDrawCount, sizeof(indirectDrawCount), VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);

    // Render pass, framebuffer and pipeline. The render pass that loads the color buffer is used after the first render
    // pass instance in the inherited re-execution variant.
    const auto renderPass = makeRenderPass(ctx.vkd, ctx.device, colorFormat);
    const auto renderPassLoad =
        makeRenderPass(ctx.vkd, ctx.device, colorFormat, VK_FORMAT_UNDEFINED, VK_ATTACHMENT_LOAD_OP_LOAD);
    const auto framebuffer =
        makeFramebuffer(ctx.vkd, ctx.device, *renderPass, colorBuffer.getImageView(), extentVk.width, extentVk.height);

    const std::vector<VkViewport> viewports(1u, makeViewport(extent));
    const std::vector<VkRect2D> scissors(1u, makeRect2D(extent));

    const auto &binaries      = context.getBinaryCollection();
    const auto vertShader     = createShaderModule(ctx.vkd, ctx.device, binaries.get("vert"));
    const auto fragShader     = createShaderModule(ctx.vkd, ctx.device, binaries.get("frag"));
    const auto pipelineLayout = makePipelineLayout(ctx.vkd, ctx.device);
    const auto pipeline       = makeGraphicsPipeline(ctx.vkd, ctx.device, *pipelineLayout, *vertShader, VK_NULL_HANDLE,
                                                     VK_NULL_HANDLE, VK_NULL_HANDLE, *fragShader, *renderPass, viewports,
                                                     scissors, VK_PRIMITIVE_TOPOLOGY_POINT_LIST);

    // Command recording.
    const auto cmdPool          = makeCommandPool(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto primaryCmdBuffer = allocateCommandBuffer(ctx.vkd, ctx.device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    std::vector<Move<VkCommandBuffer>> secondaryCmdBuffers;

    const auto recordCommonState = [&](VkCommandBuffer cmdBuffer)
    {
        const VkDeviceSize vertexBufferOffset = 0ull;
        ctx.vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);
        ctx.vkd.cmdBindVertexBuffers(cmdBuffer, 0u, 1u, &vertexBuffer->get(), &vertexBufferOffset);
    };

    const auto recordBind = [&](VkCommandBuffer cmdBuffer, uint32_t bufferIndex)
    { ctx.vkd.cmdBindIndexBuffer(cmdBuffer, indexBuffers.at(bufferIndex)->get(), 0ull, VK_INDEX_TYPE_UINT8); };

    const auto recordDraw = [&](VkCommandBuffer cmdBuffer, uint32_t drawIndex)
    {
        const auto indirectOffset = static_cast<VkDeviceSize>(drawIndex * cmdsPerDraw * indirectStride);

        switch (params->drawType)
        {
        case DrawType::DIRECT:
            ctx.vkd.cmdDrawIndexed(cmdBuffer, kChunkSize, 1u, draws.at(drawIndex).getFirstIndex(),
                                   getVertexOffset(drawIndex), 0u);
            break;
        case DrawType::INDIRECT:
            ctx.vkd.cmdDrawIndexedIndirect(cmdBuffer, indirectBuffer->get(), indirectOffset, indirectDrawCount,
                                           indirectStride);
            break;
        case DrawType::INDIRECT_COUNT:
            ctx.vkd.cmdDrawIndexedIndirectCount(cmdBuffer, indirectBuffer->get(), indirectOffset, countBuffer->get(),
                                                0ull, cmdsPerDraw, indirectStride);
            break;
        default:
            DE_ASSERT(false);
            break;
        }
    };

    const auto conditionalFlags =
        (params->inverted ? static_cast<VkConditionalRenderingFlagsEXT>(VK_CONDITIONAL_RENDERING_INVERTED_BIT_EXT) :
                            0u);
    const VkConditionalRenderingBeginInfoEXT conditionalRenderingBeginInfo = {
        VK_STRUCTURE_TYPE_CONDITIONAL_RENDERING_BEGIN_INFO_EXT, // VkStructureType sType;
        nullptr,                                                // const void* pNext;
        conditionBuffer->get(),                                 // VkBuffer buffer;
        0ull,                                                   // VkDeviceSize offset;
        conditionalFlags,                                       // VkConditionalRenderingFlagsEXT flags;
    };

    // Records the whole sequence in the primary or secondary variants.
    const auto recordSequence = [&](VkCommandBuffer cmdBuffer)
    {
        recordCommonState(cmdBuffer);

        recordBind(cmdBuffer, draws.at(0u).bufferIndex);
        recordDraw(cmdBuffer, 0u);

        ctx.vkd.cmdBeginConditionalRenderingEXT(cmdBuffer, &conditionalRenderingBeginInfo);
        recordBind(cmdBuffer, draws.at(kConditionalDraw).bufferIndex);
        recordDraw(cmdBuffer, kConditionalDraw);
        ctx.vkd.cmdEndConditionalRenderingEXT(cmdBuffer);

        DE_ASSERT(draws.at(2u).bufferIndex == draws.at(kConditionalDraw).bufferIndex); // Same binding.
        recordDraw(cmdBuffer, 2u);
    };

    // Allocates and begins a new secondary command buffer, returning its handle.
    const auto beginSecondary = [&](bool inheritConditionalRendering)
    {
        secondaryCmdBuffers.push_back(
            allocateCommandBuffer(ctx.vkd, ctx.device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY));
        const auto cmdBuffer = *secondaryCmdBuffers.back();

        const VkCommandBufferInheritanceConditionalRenderingInfoEXT conditionalRenderingInheritanceInfo = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_CONDITIONAL_RENDERING_INFO_EXT, // VkStructureType sType;
            nullptr,                                                                     // const void* pNext;
            VK_TRUE, // VkBool32 conditionalRenderingEnable;
        };

        // The render pass is compatible with renderPassLoad.
        const VkCommandBufferInheritanceInfo inheritanceInfo = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO,                              // VkStructureType sType;
            (inheritConditionalRendering ? &conditionalRenderingInheritanceInfo : nullptr), // const void* pNext;
            *renderPass,                                                                    // VkRenderPass renderPass;
            0u,                                                                             // uint32_t subpass;
            *framebuffer, // VkFramebuffer framebuffer;
            VK_FALSE,     // VkBool32 occlusionQueryEnable;
            0u,           // VkQueryControlFlags queryFlags;
            0u,           // VkQueryPipelineStatisticFlags pipelineStatistics;
        };

        // The secondary with inherited conditional rendering is executed twice in the same primary.
        const auto usageFlags = (VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT |
                                 (inheritConditionalRendering ? VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT :
                                                                VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT));

        const VkCommandBufferBeginInfo beginInfo = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,        // VkStructureType sType;
            nullptr,                                            // const void* pNext;
            static_cast<VkCommandBufferUsageFlags>(usageFlags), // VkCommandBufferUsageFlags flags;
            &inheritanceInfo, // const VkCommandBufferInheritanceInfo* pInheritanceInfo;
        };

        VK_CHECK(ctx.vkd.beginCommandBuffer(cmdBuffer, &beginInfo));
        return cmdBuffer;
    };

    // Record secondary command buffers first, one at a time, and the primary one afterwards. This way, only one command
    // buffer is being recorded at any given time.
    if (params->recordMode == RecordMode::SECONDARY)
    {
        const auto cmdBuffer = beginSecondary(false);
        recordSequence(cmdBuffer);
        endCommandBuffer(ctx.vkd, cmdBuffer);
    }
    else if (params->recordMode == RecordMode::INHERITED_REEXECUTE)
    {
        const auto first = beginSecondary(false);
        recordCommonState(first);
        recordBind(first, draws.at(0u).bufferIndex);
        recordDraw(first, 0u);
        endCommandBuffer(ctx.vkd, first);

        const auto second = beginSecondary(true);
        recordCommonState(second);
        recordBind(second, draws.at(2u).bufferIndex);
        recordDraw(second, 2u);
        endCommandBuffer(ctx.vkd, second);
    }

    const auto primary    = *primaryCmdBuffer;
    const tcu::Vec4 black = tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    const tcu::Vec4 blue  = tcu::Vec4(0.0f, 0.0f, 1.0f, 1.0f);

    beginCommandBuffer(ctx.vkd, primary);
    if (params->recordMode == RecordMode::PRIMARY)
    {
        beginRenderPass(ctx.vkd, primary, *renderPass, *framebuffer, scissors.front(), black);
        recordSequence(primary);
        endRenderPass(ctx.vkd, primary);
    }
    else if (params->recordMode == RecordMode::SECONDARY)
    {
        beginRenderPass(ctx.vkd, primary, *renderPass, *framebuffer, scissors.front(), black,
                        VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
        ctx.vkd.cmdExecuteCommands(primary, 1u, &secondaryCmdBuffers.at(0u).get());
        endRenderPass(ctx.vkd, primary);
    }
    else if (params->recordMode == RecordMode::INHERITED_REEXECUTE)
    {
        // Each render pass instance loads the results of the previous one.
        const auto attachmentBarrier =
            makeMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                              (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT));
        const auto recordBarrier = [&]()
        {
            cmdPipelineMemoryBarrier(ctx.vkd, primary, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, &attachmentBarrier);
        };
        const auto first  = secondaryCmdBuffers.at(0u).get();
        const auto second = secondaryCmdBuffers.at(1u).get();

        beginRenderPass(ctx.vkd, primary, *renderPass, *framebuffer, scissors.front(), black,
                        VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
        ctx.vkd.cmdExecuteCommands(primary, 1u, &first);
        endRenderPass(ctx.vkd, primary);
        recordBarrier();

        ctx.vkd.cmdBeginConditionalRenderingEXT(primary, &conditionalRenderingBeginInfo);
        beginRenderPass(ctx.vkd, primary, *renderPassLoad, *framebuffer, scissors.front(),
                        VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
        ctx.vkd.cmdExecuteCommands(primary, 1u, &second);
        endRenderPass(ctx.vkd, primary);
        ctx.vkd.cmdEndConditionalRenderingEXT(primary);
        recordBarrier();

        beginRenderPass(ctx.vkd, primary, *renderPassLoad, *framebuffer, scissors.front(),
                        VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
        ctx.vkd.cmdExecuteCommands(primary, 1u, &second);
        endRenderPass(ctx.vkd, primary);
    }
    else
        DE_ASSERT(false);
    copyImageToBuffer(ctx.vkd, primary, colorBuffer.getImage(), colorBuffer.getBuffer(), extent.swizzle(0, 1));
    endCommandBuffer(ctx.vkd, primary);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, primary);

    // Reference: blue rows for the executed draws, black for the skipped draw and the poison row.
    const auto tcuFormat = mapVkFormat(colorFormat);
    tcu::TextureLevel refLevel(tcuFormat, extent.x(), extent.y(), extent.z());
    tcu::PixelBufferAccess reference = refLevel.getAccess();

    for (uint32_t y = 0u; y < kHeight; ++y)
    {
        const bool isPoisonRow = (y == kPoisonRow);
        const bool isSkipped   = (y == kConditionalDraw && !params->expectExecution);
        const auto &color      = ((isPoisonRow || isSkipped) ? black : blue);

        for (uint32_t x = 0u; x < kWidth; ++x)
            reference.setPixel(color, static_cast<int>(x), static_cast<int>(y));
    }

    invalidateAlloc(ctx.vkd, ctx.device, colorBuffer.getBufferAllocation());
    tcu::ConstPixelBufferAccess result(tcuFormat, extent, colorBuffer.getBufferAllocation().getHostPtr());

    auto &log = context.getTestContext().getLog();
    if (params->recordMode == RecordMode::INHERITED_REEXECUTE)
        log << tcu::TestLog::Message << "Condition value: " << conditionValue
            << "; the secondary with draw 2 is executed with its draw discarded, then executed again normally"
            << tcu::TestLog::EndMessage;
    else
        log << tcu::TestLog::Message << "Condition value: " << conditionValue << (params->inverted ? " (inverted)" : "")
            << "; expecting draw " << kConditionalDraw << " to be "
            << (params->expectExecution ? "executed" : "skipped") << tcu::TestLog::EndMessage;

    const tcu::Vec4 threshold(0.0f);
    if (!tcu::floatThresholdCompare(log, "ColorBuffer", "", reference, result, threshold, tcu::COMPARE_LOG_ON_ERROR))
        TCU_FAIL("Unexpected contents in color buffer; check log for details --");

    return tcu::TestStatus::pass("Pass");
}

void addCases(tcu::TestCaseGroup *group, RecordMode recordMode)
{
    const struct
    {
        DrawType drawType;
        const char *name;
    } drawTypeCases[] = {
        {DrawType::DIRECT, "draw_indexed"},
        {DrawType::INDIRECT, "draw_indexed_indirect"},
        {DrawType::INDIRECT_COUNT, "draw_indexed_indirect_count"},
    };

    for (const auto &drawTypeCase : drawTypeCases)
    {
        if (recordMode == RecordMode::INHERITED_REEXECUTE)
        {
            // The first execution of the second secondary command buffer is discarded, with a zero condition value.
            const auto params = std::make_shared<const Params>(Params{drawTypeCase.drawType, recordMode, false, false});
            addFunctionCaseWithPrograms(group, drawTypeCase.name, checkSupport, initPrograms, testFunction, params);
        }
        else
        {
            for (const bool expectExecution : {false, true})
                for (const bool inverted : {false, true})
                {
                    const auto params = std::make_shared<const Params>(
                        Params{drawTypeCase.drawType, recordMode, expectExecution, inverted});
                    const std::string name = std::string(drawTypeCase.name) +
                                             (expectExecution ? "_executed" : "_skipped") +
                                             (inverted ? "_inverted" : "");
                    addFunctionCaseWithPrograms(group, name, checkSupport, initPrograms, testFunction, params);
                }
        }
    }
}

void createChildren(tcu::TestCaseGroup *group)
{
    addTestGroup2(group, "primary", [](tcu::TestCaseGroup *subgroup) { addCases(subgroup, RecordMode::PRIMARY); });
    addTestGroup2(group, "secondary", [](tcu::TestCaseGroup *subgroup) { addCases(subgroup, RecordMode::SECONDARY); });
    addTestGroup2(group, "inherited_reexecute",
                  [](tcu::TestCaseGroup *subgroup) { addCases(subgroup, RecordMode::INHERITED_REEXECUTE); });
}

} // namespace

tcu::TestCaseGroup *createIndexTypeUint8Tests(tcu::TestContext &testCtx)
{
    return createTestGroup2(testCtx, "index_type_uint8", createChildren);
}

} // namespace conditional
} // namespace vkt
