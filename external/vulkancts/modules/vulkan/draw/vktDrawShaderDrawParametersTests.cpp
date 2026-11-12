/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2016 The Khronos Group Inc.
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
 * \brief VK_KHR_shader_draw_parameters tests
 *//*--------------------------------------------------------------------*/

#include "vktDrawShaderDrawParametersTests.hpp"

#include "vktTestCaseUtil.hpp"
#include "vktDrawTestCaseUtil.hpp"
#include "vktDrawBaseClass.hpp"

#include "vkQueryUtil.hpp"
#include "vkCmdUtil.hpp"

#include "tcuTestLog.hpp"
#include "tcuImageCompare.hpp"
#include "tcuTextureUtil.hpp"

#include "deSTLUtil.hpp"

#include <cstring>
#include <limits>
#include <vector>

namespace vkt::Draw
{
namespace
{

enum TestFlagBits
{
    TEST_FLAG_INSTANCED      = 1u << 0,
    TEST_FLAG_INDEXED        = 1u << 1,
    TEST_FLAG_INDIRECT       = 1u << 2,
    TEST_FLAG_MULTIDRAW      = 1u << 3, //!< multiDrawIndirect
    TEST_FLAG_FIRST_INSTANCE = 1u << 4, //!< drawIndirectFirstInstance
    TEST_FLAG_BASE_VERT_ONLY = 1u << 5,
    TEST_FLAG_BASE_INST_ONLY = 1u << 6,
    TEST_FLAG_INDEX_UINT8    = 1u << 7, //!< VK_INDEX_TYPE_UINT8 instead of VK_INDEX_TYPE_UINT32
};
typedef uint32_t TestFlags;

struct FlagsTestSpec : public TestSpecBase
{
    TestFlags flags;

    FlagsTestSpec(const SharedGroupParams groupParams_)
        : TestSpecBase{{}, vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, groupParams_}
    {
    }
};

enum Constants
{
    // \note Data layout in buffers (junk data and good data is intertwined).
    //       Values are largely arbitrary, but we try to avoid "nice" numbers to make sure the test doesn't pass by accident.
    NUM_VERTICES            = 4,  //!< number of consecutive good vertices
    NDX_FIRST_VERTEX        = 2,  //!< index of first good vertex data
    NDX_SECOND_VERTEX       = 9,  //!< index of second good vertex data
    NDX_FIRST_INDEX         = 11, //!< index of a first good index (in index data)
    NDX_SECOND_INDEX        = 17, //!< index of a second good index
    OFFSET_FIRST_INDEX      = 1,  //!< offset added to the first index
    OFFSET_SECOND_INDEX     = 4,  //!< offset added to the second index
    MAX_INSTANCE_COUNT      = 3,  //!< max number of draw instances
    MAX_INDIRECT_DRAW_COUNT = 3,  //!< max drawCount of indirect calls
};

// 8-bit index variants (TEST_FLAG_INDEX_UINT8)
// ===========================================
//
// The draw calls (firstIndex, indexCount, drawCount, instances) and the expected image are the same as in the 32-bit
// index variants, but the data layout is different so that 8-bit index handling is actually stressed:
//
// - The vertex buffer has UINT8_VERTEX_COUNT vertices. They are all poison vertices, except for the good vertices of
//   the two index chunks, at UINT8_FIRST_GOOD_VERTEX and UINT8_SECOND_GOOD_VERTEX.
// - The first chunk stores 252..255 (255 included, primitive restart is disabled) and uses vertexOffset 48, so the
//   final vertex indices (300..303) are > 255. This chunk is used by all draws except the second indirect draw.
// - The second chunk stores 97..100 and uses vertexOffset -36 (vertices 61..64), so gl_BaseVertex is negative.
// - The index buffer is bound at an odd offset (UINT8_BIND_OFFSET). All unused index bytes (including the ones before
//   the bind offset) are UINT8_UNUSED_INDEX_VALUE.
// - checkUint8Layout() makes sure that unused indices, the wrong chunk, a missing vertexOffset and a sign-extended
//   first chunk all land on poison vertices inside the vertex buffer.
//
// The vertex shaders for these variants (*Uint8.vert) check both gl_VertexIndex (against the good vertex position) and
// gl_VertexIndex - gl_BaseVertex (against the stored index), so implementations that emulate 8-bit indices (e.g. by
// converting the index buffer or by using non-indexed draws) must keep gl_VertexIndex equal to index + vertexOffset and
// gl_BaseVertex equal to vertexOffset, in addition to keeping gl_DrawID and gl_BaseInstance.
constexpr uint32_t UINT8_VERTEX_COUNT       = 320u; //!< vertex buffer size in vertices
constexpr uint32_t UINT8_FIRST_GOOD_VERTEX  = 300u; //!< position of the good vertices of the first chunk
constexpr uint32_t UINT8_SECOND_GOOD_VERTEX = 61u;  //!< position of the good vertices of the second chunk
constexpr uint32_t UINT8_FIRST_INDEX_VALUE  = 252u; //!< first stored index of the first chunk
constexpr uint32_t UINT8_SECOND_INDEX_VALUE = 97u;  //!< first stored index of the second chunk
constexpr uint32_t UINT8_UNUSED_INDEX_VALUE = 77u;  //!< value of unused index bytes
constexpr uint32_t UINT8_BIND_OFFSET        = 3u;   //!< index buffer bind offset in bytes
constexpr int32_t UINT8_FIRST_VERTEX_OFFSET = static_cast<int32_t>(UINT8_FIRST_GOOD_VERTEX - UINT8_FIRST_INDEX_VALUE);
constexpr int32_t UINT8_SECOND_VERTEX_OFFSET =
    static_cast<int32_t>(UINT8_SECOND_GOOD_VERTEX) - static_cast<int32_t>(UINT8_SECOND_INDEX_VALUE);

constexpr bool isUint8PoisonVertex(int32_t vertexIndex)
{
    const auto inChunk = [](int32_t v, uint32_t first)
    { return (v >= static_cast<int32_t>(first) && v < static_cast<int32_t>(first + NUM_VERTICES)); };

    return (vertexIndex >= 0 && vertexIndex < static_cast<int32_t>(UINT8_VERTEX_COUNT) &&
            !inChunk(vertexIndex, UINT8_FIRST_GOOD_VERTEX) && !inChunk(vertexIndex, UINT8_SECOND_GOOD_VERTEX));
}

constexpr bool checkUint8Layout(void)
{
    const int32_t offsets[] = {UINT8_FIRST_VERTEX_OFFSET, UINT8_SECOND_VERTEX_OFFSET};
    const auto unused       = static_cast<int32_t>(UINT8_UNUSED_INDEX_VALUE);
    const auto first        = static_cast<int32_t>(UINT8_FIRST_INDEX_VALUE);
    const auto second       = static_cast<int32_t>(UINT8_SECOND_INDEX_VALUE);

    // Final vertex indices > 255 in the first chunk and a negative vertex offset in the second one.
    if (first + UINT8_FIRST_VERTEX_OFFSET <= 255 || UINT8_SECOND_VERTEX_OFFSET >= 0)
        return false;

    // The 8-bit values must fit and the first chunk must include 255.
    if (first + static_cast<int32_t>(NUM_VERTICES) - 1 != 255 || second + static_cast<int32_t>(NUM_VERTICES) > 128 ||
        unused >= 128)
        return false;

    for (const auto offset : offsets)
    {
        if (!isUint8PoisonVertex(unused + offset))
            return false;
    }

    for (int32_t i = 0; i < static_cast<int32_t>(NUM_VERTICES); ++i)
    {
        // Wrong chunk, missing vertex offset and sign extension (the second chunk is below 128).
        if (!isUint8PoisonVertex(first + i + UINT8_SECOND_VERTEX_OFFSET) ||
            !isUint8PoisonVertex(second + i + UINT8_FIRST_VERTEX_OFFSET) || !isUint8PoisonVertex(first + i) ||
            !isUint8PoisonVertex(second + i) || !isUint8PoisonVertex(first + i - 256 + UINT8_FIRST_VERTEX_OFFSET))
            return false;
    }

    return true;
}
static_assert(checkUint8Layout(), "Bad 8-bit index layout");

class DrawTest : public DrawTestsBaseClass
{
public:
    typedef FlagsTestSpec TestSpec;
    DrawTest(Context &context, TestSpec testSpec);
    tcu::TestStatus iterate(void);

private:
    template <typename T, std::size_t N>
    void setIndirectCommand(const T (&pCmdData)[N]);

    void drawReferenceImage(const tcu::PixelBufferAccess &refImage) const;

    bool isInstanced(void) const
    {
        return (m_flags & TEST_FLAG_INSTANCED) != 0;
    }
    bool isIndexed(void) const
    {
        return (m_flags & TEST_FLAG_INDEXED) != 0;
    }
    bool isIndirect(void) const
    {
        return (m_flags & TEST_FLAG_INDIRECT) != 0;
    }
    bool isMultiDraw(void) const
    {
        return (m_flags & TEST_FLAG_MULTIDRAW) != 0;
    }
    bool isFirstInstance(void) const
    {
        return (m_flags & TEST_FLAG_FIRST_INSTANCE) != 0;
    }
    bool isBaseVertOnly(void) const
    {
        return (m_flags & TEST_FLAG_BASE_VERT_ONLY) != 0;
    }
    bool isBaseInstOnly(void) const
    {
        return (m_flags & TEST_FLAG_BASE_INST_ONLY) != 0;
    }
    bool isIndexUint8(void) const
    {
        return (m_flags & TEST_FLAG_INDEX_UINT8) != 0;
    }

    // Stored index value for the first good vertex of each chunk.
    uint32_t getFirstIndexValue(void) const
    {
        return isIndexUint8() ? UINT8_FIRST_INDEX_VALUE : static_cast<uint32_t>(NDX_FIRST_VERTEX - OFFSET_FIRST_INDEX);
    }
    uint32_t getSecondIndexValue(void) const
    {
        return isIndexUint8() ? UINT8_SECOND_INDEX_VALUE :
                                static_cast<uint32_t>(NDX_SECOND_VERTEX - OFFSET_SECOND_INDEX);
    }

    uint32_t getUnusedIndexValue(void) const
    {
        return isIndexUint8() ? UINT8_UNUSED_INDEX_VALUE : 0u;
    }

    // vertexOffset that makes each chunk land on its good vertices.
    int32_t getFirstVertexOffset(void) const
    {
        return isIndexUint8() ? UINT8_FIRST_VERTEX_OFFSET : static_cast<int32_t>(OFFSET_FIRST_INDEX);
    }
    int32_t getSecondVertexOffset(void) const
    {
        return isIndexUint8() ? UINT8_SECOND_VERTEX_OFFSET : static_cast<int32_t>(OFFSET_SECOND_INDEX);
    }

    vk::VkDeviceSize getIndexBindOffset(void) const
    {
        return static_cast<vk::VkDeviceSize>(isIndexUint8() ? UINT8_BIND_OFFSET : 0u);
    }

    vk::VkIndexType getIndexType(void) const
    {
        return (isIndexUint8() ? vk::VK_INDEX_TYPE_UINT8 : vk::VK_INDEX_TYPE_UINT32);
    }

    void draw(vk::VkCommandBuffer cmdBuffer);

#ifndef CTS_USES_VULKANSC
    void beginSecondaryCmdBuffer(vk::VkRenderingFlagsKHR renderingFlags = 0u);
#endif // CTS_USES_VULKANSC

    const TestFlags m_flags;
    de::SharedPtr<Buffer> m_indexBuffer;
    de::SharedPtr<Buffer> m_indirectBuffer;
};

DrawTest::DrawTest(Context &context, TestSpec testSpec)
    : DrawTestsBaseClass(context, testSpec.shaders[glu::SHADERTYPE_VERTEX], testSpec.shaders[glu::SHADERTYPE_FRAGMENT],
                         testSpec.groupParams, testSpec.topology)
    , m_flags(testSpec.flags)
{
    DE_ASSERT(m_topology == vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
    DE_ASSERT(!isMultiDraw() || isIndirect());
    DE_ASSERT(!isFirstInstance() || (isIndirect() && isInstanced()));
    DE_ASSERT(!isIndexUint8() || (isIndexed() && !isBaseVertOnly() && !isBaseInstOnly()));

    // Vertex data
    if (!isIndexUint8())
    {
        int refIndex = NDX_FIRST_VERTEX - OFFSET_FIRST_INDEX;

        m_data.emplace_back(tcu::Vec4(1.0f, -1.0f, 1.0f, 1.0f), tcu::Vec4(1.0f), -1);
        m_data.emplace_back(tcu::Vec4(-1.0f, 1.0f, 1.0f, 1.0f), tcu::Vec4(1.0f), -1);

        if (!isIndexed() || isBaseInstOnly())
            refIndex = 0;

        m_data.emplace_back(tcu::Vec4(-0.3f, -0.3f, 1.0f, 1.0f), tcu::Vec4(1.0f), refIndex++);
        m_data.emplace_back(tcu::Vec4(-0.3f, 0.3f, 1.0f, 1.0f), tcu::Vec4(1.0f), refIndex++);
        m_data.emplace_back(tcu::Vec4(0.3f, -0.3f, 1.0f, 1.0f), tcu::Vec4(1.0f), refIndex++);
        m_data.emplace_back(tcu::Vec4(0.3f, 0.3f, 1.0f, 1.0f), tcu::Vec4(1.0f), refIndex++);

        m_data.emplace_back(tcu::Vec4(-1.0f, 1.0f, 1.0f, 1.0f), tcu::Vec4(1.0f), -1);
        m_data.emplace_back(tcu::Vec4(1.0f, -1.0f, 1.0f, 1.0f), tcu::Vec4(1.0f), -1);
        m_data.emplace_back(tcu::Vec4(-1.0f, -1.0f, 1.0f, 1.0f), tcu::Vec4(1.0f), -1);

        if (!isIndexed() || isBaseInstOnly())
            refIndex = 0;

        m_data.emplace_back(tcu::Vec4(-0.3f, -0.3f, 1.0f, 1.0f), tcu::Vec4(1.0f), refIndex++);
        m_data.emplace_back(tcu::Vec4(-0.3f, 0.3f, 1.0f, 1.0f), tcu::Vec4(1.0f), refIndex++);
        m_data.emplace_back(tcu::Vec4(0.3f, -0.3f, 1.0f, 1.0f), tcu::Vec4(1.0f), refIndex++);
        m_data.emplace_back(tcu::Vec4(0.3f, 0.3f, 1.0f, 1.0f), tcu::Vec4(1.0f), refIndex++);

        m_data.emplace_back(tcu::Vec4(-1.0f, 1.0f, 1.0f, 1.0f), tcu::Vec4(1.0f), -1);
        m_data.emplace_back(tcu::Vec4(1.0f, -1.0f, 1.0f, 1.0f), tcu::Vec4(1.0f), -1);

        // Make sure constants are up to date
        DE_ASSERT(m_data.size() == NDX_SECOND_VERTEX + NUM_VERTICES + 2);
        DE_ASSERT(NDX_SECOND_VERTEX - NDX_FIRST_VERTEX - NUM_VERTICES == 3);
    }
    else
    {
        // See the 8-bit index variants description above.
        const tcu::Vec4 poisonPositions[] = {
            tcu::Vec4(1.0f, -1.0f, 1.0f, 1.0f),
            tcu::Vec4(-1.0f, 1.0f, 1.0f, 1.0f),
            tcu::Vec4(-1.0f, -1.0f, 1.0f, 1.0f),
        };
        const tcu::Vec4 goodPositions[] = {
            tcu::Vec4(-0.3f, -0.3f, 1.0f, 1.0f),
            tcu::Vec4(-0.3f, 0.3f, 1.0f, 1.0f),
            tcu::Vec4(0.3f, -0.3f, 1.0f, 1.0f),
            tcu::Vec4(0.3f, 0.3f, 1.0f, 1.0f),
        };
        DE_STATIC_ASSERT(DE_LENGTH_OF_ARRAY(goodPositions) == NUM_VERTICES);

        const auto addPoisonVerticesUntil = [&](uint32_t vertexCount)
        {
            while (m_data.size() < vertexCount)
            {
                const auto &position = poisonPositions[m_data.size() % de::arrayLength(poisonPositions)];
                m_data.emplace_back(position, tcu::Vec4(1.0f), -1);
            }
        };
        const auto addGoodVertices = [&](uint32_t firstIndexValue)
        {
            for (uint32_t i = 0u; i < NUM_VERTICES; ++i)
            {
                // Packed reference for the shader: expected gl_VertexIndex and stored index.
                const auto vertexIndex = static_cast<uint32_t>(m_data.size());
                m_data.emplace_back(goodPositions[i], tcu::Vec4(1.0f), (vertexIndex << 8) | (firstIndexValue + i));
            }
        };

        addPoisonVerticesUntil(UINT8_SECOND_GOOD_VERTEX);
        addGoodVertices(UINT8_SECOND_INDEX_VALUE);
        addPoisonVerticesUntil(UINT8_FIRST_GOOD_VERTEX);
        addGoodVertices(UINT8_FIRST_INDEX_VALUE);
        addPoisonVerticesUntil(UINT8_VERTEX_COUNT);
    }

    if (isIndirect())
    {
        const std::size_t indirectBufferSize =
            MAX_INDIRECT_DRAW_COUNT * 32; // space for COUNT commands plus some gratuitous padding
        m_indirectBuffer = Buffer::createAndAlloc(
            m_vk, m_context.getDevice(), BufferCreateInfo(indirectBufferSize, vk::VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT),
            m_context.getDefaultAllocator(), vk::MemoryRequirement::HostVisible);

        std::memset(m_indirectBuffer->getBoundMemory().getHostPtr(), 0, indirectBufferSize);
        vk::flushMappedMemoryRange(m_vk, m_context.getDevice(), m_indirectBuffer->getBoundMemory().getMemory(),
                                   m_indirectBuffer->getBoundMemory().getOffset(), VK_WHOLE_SIZE);
    }

    if (isIndexed())
    {
        DE_ASSERT(NDX_FIRST_INDEX + NUM_VERTICES <= NDX_SECOND_INDEX);

        std::vector<uint32_t> indexValues(NDX_SECOND_INDEX + NUM_VERTICES, getUnusedIndexValue());

        for (uint32_t i = 0; i < NUM_VERTICES; i++)
        {
            indexValues[NDX_FIRST_INDEX + i]  = getFirstIndexValue() + i;
            indexValues[NDX_SECOND_INDEX + i] = getSecondIndexValue() + i;
        }

        const std::size_t indexSize       = (isIndexUint8() ? sizeof(uint8_t) : sizeof(uint32_t));
        const auto bindOffset             = static_cast<std::size_t>(getIndexBindOffset());
        const std::size_t indexBufferSize = bindOffset + indexSize * indexValues.size();
        m_indexBuffer                     = Buffer::createAndAlloc(m_vk, m_context.getDevice(),
                                                                   BufferCreateInfo(indexBufferSize, vk::VK_BUFFER_USAGE_INDEX_BUFFER_BIT),
                                                                   m_context.getDefaultAllocator(), vk::MemoryRequirement::HostVisible);
        auto *bufferData                  = static_cast<uint8_t *>(m_indexBuffer->getBoundMemory().getHostPtr());

        std::memset(bufferData, static_cast<int>(getUnusedIndexValue()), bindOffset);

        if (isIndexUint8())
        {
            for (std::size_t i = 0; i < indexValues.size(); ++i)
            {
                DE_ASSERT(indexValues[i] <= std::numeric_limits<uint8_t>::max());
                bufferData[bindOffset + i] = static_cast<uint8_t>(indexValues[i]);
            }
        }
        else
            std::memcpy(bufferData + bindOffset, de::dataOrNull(indexValues), indexSize * indexValues.size());

        vk::flushMappedMemoryRange(m_vk, m_context.getDevice(), m_indexBuffer->getBoundMemory().getMemory(),
                                   m_indexBuffer->getBoundMemory().getOffset(), VK_WHOLE_SIZE);
    }

    initialize();
}

template <typename T, std::size_t N>
void DrawTest::setIndirectCommand(const T (&pCmdData)[N])
{
    DE_ASSERT(N != 0 && N <= MAX_INDIRECT_DRAW_COUNT);

    const std::size_t dataSize = N * sizeof(T);

    std::memcpy(m_indirectBuffer->getBoundMemory().getHostPtr(), pCmdData, dataSize);
    vk::flushMappedMemoryRange(m_vk, m_context.getDevice(), m_indirectBuffer->getBoundMemory().getMemory(),
                               m_indirectBuffer->getBoundMemory().getOffset(), VK_WHOLE_SIZE);
}

//! This function must be kept in sync with the shader.
void DrawTest::drawReferenceImage(const tcu::PixelBufferAccess &refImage) const
{
    using tcu::IVec4;
    using tcu::Vec2;
    using tcu::Vec4;

    const Vec2 perInstanceOffset[] = {Vec2(0.0f, 0.0f), Vec2(-0.3f, 0.0f), Vec2(0.0f, 0.3f)};
    const Vec2 perDrawOffset[]     = {Vec2(0.0f, 0.0f), Vec2(-0.3f, -0.3f), Vec2(0.3f, 0.3f)};
    const Vec4 allColors[]         = {Vec4(1.0f), Vec4(0.0f, 0.0f, 1.0f, 1.0f), Vec4(0.0f, 1.0f, 0.0f, 1.0f)};
    const int numInstances         = isInstanced() ? MAX_INSTANCE_COUNT : 1;
    const int numIndirectDraws     = isMultiDraw() ? MAX_INDIRECT_DRAW_COUNT : 1;
    const int rectWidth            = static_cast<int>(static_cast<float>(m_renderWidth) * 0.6f / 2.0f);
    const int rectHeight           = static_cast<int>(static_cast<float>(m_renderHeight) * 0.6f / 2.0f);

    DE_ASSERT(DE_LENGTH_OF_ARRAY(perInstanceOffset) >= numInstances);
    DE_ASSERT(DE_LENGTH_OF_ARRAY(allColors) >= numInstances && DE_LENGTH_OF_ARRAY(allColors) >= numIndirectDraws);
    DE_ASSERT(DE_LENGTH_OF_ARRAY(perDrawOffset) >= numIndirectDraws);

    tcu::clear(refImage, tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f));

    for (int drawNdx = 0; drawNdx < numIndirectDraws; ++drawNdx)
        for (int instanceNdx = 0; instanceNdx < numInstances; ++instanceNdx)
        {
            const Vec2 offset = perInstanceOffset[instanceNdx] + perDrawOffset[drawNdx];
            const Vec4 &color = allColors[isMultiDraw() ? drawNdx : instanceNdx];
            int x             = static_cast<int>(static_cast<float>(m_renderWidth) * (1.0f - 0.3f + offset.x()) / 2.0f);
            int y = static_cast<int>(static_cast<float>(m_renderHeight) * (1.0f - 0.3f + offset.y()) / 2.0f);

            tcu::clear(tcu::getSubregion(refImage, x, y, rectWidth, rectHeight), color);
        }
}

tcu::TestStatus DrawTest::iterate(void)
{
    // Draw
#ifndef CTS_USES_VULKANSC
    if (m_groupParams->useSecondaryCmdBuffer)
    {
        // record secondary command buffer
        if (m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
        {
            beginSecondaryCmdBuffer(vk::VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT);
            beginDynamicRender(*m_secCmdBuffer);
        }
        else
            beginSecondaryCmdBuffer();

        draw(*m_secCmdBuffer);

        if (m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
            endDynamicRender(*m_secCmdBuffer);

        endCommandBuffer(m_vk, *m_secCmdBuffer);

        // record primary command buffer
        beginCommandBuffer(m_vk, *m_cmdBuffer, 0u);

        preRenderBarriers();

        if (!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
            beginDynamicRender(*m_cmdBuffer, vk::VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT);

        m_vk.cmdExecuteCommands(*m_cmdBuffer, 1u, &*m_secCmdBuffer);

        if (!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
            endDynamicRender(*m_cmdBuffer);

        endCommandBuffer(m_vk, *m_cmdBuffer);
    }
    else if (m_groupParams->useDynamicRendering)
    {
        beginCommandBuffer(m_vk, *m_cmdBuffer, 0u);
        preRenderBarriers();
        beginDynamicRender(*m_cmdBuffer);
        draw(*m_cmdBuffer);
        endDynamicRender(*m_cmdBuffer);
        endCommandBuffer(m_vk, *m_cmdBuffer);
    }
#endif // CTS_USES_VULKANSC

    if (!m_groupParams->useDynamicRendering)
    {
        beginCommandBuffer(m_vk, *m_cmdBuffer, 0u);
        preRenderBarriers();
        beginLegacyRender(*m_cmdBuffer);
        draw(*m_cmdBuffer);
        endLegacyRender(*m_cmdBuffer);
        endCommandBuffer(m_vk, *m_cmdBuffer);
    }

    // Submit
    {
        const vk::VkQueue queue   = m_context.getUniversalQueue();
        const vk::VkDevice device = m_context.getDevice();

        submitCommandsAndWait(m_vk, device, queue, m_cmdBuffer.get());
    }

    // Validate
    {
        tcu::TextureLevel referenceFrame(vk::mapVkFormat(m_colorAttachmentFormat),
                                         static_cast<int>(0.5f + static_cast<float>(m_renderWidth)),
                                         static_cast<int>(0.5f + static_cast<float>(m_renderHeight)));

        drawReferenceImage(referenceFrame.getAccess());

        const vk::VkOffset3D zeroOffset                 = {0, 0, 0};
        const tcu::ConstPixelBufferAccess renderedFrame = m_colorTargetImage->readSurface(
            m_context.getUniversalQueue(), m_context.getDefaultAllocator(), vk::VK_IMAGE_LAYOUT_GENERAL, zeroOffset,
            m_renderWidth, m_renderHeight, vk::VK_IMAGE_ASPECT_COLOR_BIT);

        if (!tcu::fuzzyCompare(m_context.getTestContext().getLog(), "Result", "Image comparison result",
                               referenceFrame.getAccess(), renderedFrame, 0.05f, tcu::COMPARE_LOG_RESULT))
            return tcu::TestStatus::fail("Rendered image is incorrect");
        else
            return tcu::TestStatus::pass("OK");
    }
}

#ifndef CTS_USES_VULKANSC
void DrawTest::beginSecondaryCmdBuffer(vk::VkRenderingFlagsKHR renderingFlags)
{
    vk::VkCommandBufferInheritanceRenderingInfoKHR inheritanceRenderingInfo{
        vk::VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO_KHR, // VkStructureType sType;
        nullptr,                                                             // const void* pNext;
        renderingFlags,                                                      // VkRenderingFlagsKHR flags;
        0u,                                                                  // uint32_t viewMask;
        1u,                                                                  // uint32_t colorAttachmentCount;
        &m_colorAttachmentFormat,                                            // const VkFormat* pColorAttachmentFormats;
        vk::VK_FORMAT_UNDEFINED,                                             // VkFormat depthAttachmentFormat;
        vk::VK_FORMAT_UNDEFINED,                                             // VkFormat stencilAttachmentFormat;
        vk::VK_SAMPLE_COUNT_1_BIT, // VkSampleCountFlagBits rasterizationSamples;
    };
    const vk::VkCommandBufferInheritanceInfo bufferInheritanceInfo = vk::initVulkanStructure(&inheritanceRenderingInfo);

    vk::VkCommandBufferUsageFlags usageFlags = vk::VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
        usageFlags |= vk::VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;

    const vk::VkCommandBufferBeginInfo commandBufBeginParams{
        vk::VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, // VkStructureType sType;
        nullptr,                                         // const void* pNext;
        usageFlags,                                      // VkCommandBufferUsageFlags flags;
        &bufferInheritanceInfo};

    VK_CHECK(m_vk.beginCommandBuffer(*m_secCmdBuffer, &commandBufBeginParams));
}
#endif // CTS_USES_VULKANSC

void DrawTest::draw(vk::VkCommandBuffer cmdBuffer)
{
    const vk::VkDeviceSize vertexBufferOffset = 0;
    const vk::VkBuffer vertexBuffer           = m_vertexBuffer->object();

    m_vk.cmdBindVertexBuffers(cmdBuffer, 0, 1, &vertexBuffer, &vertexBufferOffset);
    m_vk.cmdBindPipeline(cmdBuffer, vk::VK_PIPELINE_BIND_POINT_GRAPHICS, *m_pipeline);

    if (isIndexed())
        m_vk.cmdBindIndexBuffer(cmdBuffer, m_indexBuffer->object(), getIndexBindOffset(), getIndexType());

    const uint32_t numInstances = isInstanced() ? MAX_INSTANCE_COUNT : 1;

    if (isIndirect())
    {
        if (isIndexed())
        {
            const vk::VkDrawIndexedIndirectCommand commands[]{
                // indexCount, instanceCount, firstIndex, vertexOffset, firstInstance
                {NUM_VERTICES, numInstances, NDX_FIRST_INDEX, getFirstVertexOffset(), (isFirstInstance() ? 2u : 0u)},
                {NUM_VERTICES, numInstances, NDX_SECOND_INDEX, getSecondVertexOffset(), (isFirstInstance() ? 1u : 0u)},
                {NUM_VERTICES, numInstances, NDX_FIRST_INDEX, getFirstVertexOffset(), (isFirstInstance() ? 3u : 0u)},
            };
            setIndirectCommand(commands);
        }
        else
        {
            const vk::VkDrawIndirectCommand commands[]{
                // vertexCount, instanceCount, firstVertex, firstInstance
                {NUM_VERTICES, numInstances, NDX_FIRST_VERTEX, (isFirstInstance() ? 2u : 0u)},
                {NUM_VERTICES, numInstances, NDX_SECOND_VERTEX, (isFirstInstance() ? 1u : 0u)},
                {NUM_VERTICES, numInstances, NDX_FIRST_VERTEX, (isFirstInstance() ? 3u : 0u)},
            };
            setIndirectCommand(commands);
        }

        const uint32_t numIndirectDraws = isMultiDraw() ? MAX_INDIRECT_DRAW_COUNT : 1;

        if (isIndexed())
            m_vk.cmdDrawIndexedIndirect(cmdBuffer, m_indirectBuffer->object(), 0ull, numIndirectDraws,
                                        sizeof(vk::VkDrawIndexedIndirectCommand));
        else
            m_vk.cmdDrawIndirect(cmdBuffer, m_indirectBuffer->object(), 0ull, numIndirectDraws,
                                 sizeof(vk::VkDrawIndirectCommand));
    }
    else
    {
        const uint32_t firstInstance = isBaseVertOnly() ? 0 : 2;

        if (isIndexed())
        {
            m_vk.cmdDrawIndexed(cmdBuffer, NUM_VERTICES, numInstances, NDX_FIRST_INDEX, getFirstVertexOffset(),
                                firstInstance);
        }
        else
            m_vk.cmdDraw(cmdBuffer, NUM_VERTICES, numInstances, NDX_FIRST_VERTEX, firstInstance);
    }
}

void checkSupport(Context &context, DrawTest::TestSpec testSpec)
{
    context.requireDeviceFunctionality("VK_KHR_shader_draw_parameters");

    // Shader draw parameters is part of Vulkan 1.1 but is optional
    if (context.contextSupports(vk::ApiVersion(0, 1, 1, 0)))
    {
        // Check if shader draw parameters is supported on the physical device.
        if (context.getShaderDrawParametersFeatures().shaderDrawParameters == VK_FALSE)
            TCU_THROW(NotSupportedError, "shaderDrawParameters feature not supported by the device");
    }

    if (testSpec.groupParams->useDynamicRendering)
        context.requireDeviceFunctionality("VK_KHR_dynamic_rendering");

    if (testSpec.flags & TEST_FLAG_MULTIDRAW)
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_MULTI_DRAW_INDIRECT);

    if (testSpec.flags & TEST_FLAG_FIRST_INSTANCE)
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_DRAW_INDIRECT_FIRST_INSTANCE);

    if ((testSpec.flags & TEST_FLAG_INDEX_UINT8) && !context.getIndexTypeUint8Features().indexTypeUint8)
        TCU_THROW(NotSupportedError, "indexTypeUint8 not supported");
}

void addDrawCase(tcu::TestCaseGroup *group, DrawTest::TestSpec testSpec, const TestFlags flags)
{
    std::ostringstream name;
    name << "draw";

    if (flags & TEST_FLAG_INDEXED)
        name << "_indexed";
    if (flags & TEST_FLAG_INDIRECT)
        name << "_indirect";
    if (flags & TEST_FLAG_INSTANCED)
        name << "_instanced";
    if (flags & TEST_FLAG_FIRST_INSTANCE)
        name << "_first_instance";
    if (flags & TEST_FLAG_INDEX_UINT8)
        name << "_uint8";

    testSpec.flags |= flags;

    group->addChild(new InstanceFactory<DrawTest, FunctionSupport1<DrawTest::TestSpec>>(
        group->getTestContext(), name.str(), testSpec,
        FunctionSupport1<DrawTest::TestSpec>::Args(checkSupport, testSpec)));
}

} // namespace

ShaderDrawParametersTests::ShaderDrawParametersTests(tcu::TestContext &testCtx, const SharedGroupParams groupParams)
    : TestCaseGroup(testCtx, "shader_draw_parameters")
    , m_groupParams(groupParams)
{
}

void ShaderDrawParametersTests::init(void)
{
    {
        DrawTest::TestSpec testSpec(m_groupParams);
        testSpec.shaders[glu::SHADERTYPE_VERTEX]   = "vulkan/draw/VertexFetchShaderDrawParameters.vert";
        testSpec.shaders[glu::SHADERTYPE_FRAGMENT] = "vulkan/draw/VertexFetch.frag";
        testSpec.topology                          = vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        testSpec.flags                             = 0;

        auto constructTestGroup = [](const char *name, tcu::TestContext &tc, const DrawTest::TestSpec &ts)
        {
            de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(tc, name));
            addDrawCase(group.get(), ts, 0);
            addDrawCase(group.get(), ts, TEST_FLAG_INDEXED);
            addDrawCase(group.get(), ts, TEST_FLAG_INDIRECT);
            addDrawCase(group.get(), ts, TEST_FLAG_INDEXED | TEST_FLAG_INDIRECT);
            return group;
        };

        {
            auto group = constructTestGroup("base_vertex", getTestContext(), testSpec);

            auto uint8Spec                            = testSpec;
            uint8Spec.shaders[glu::SHADERTYPE_VERTEX] = "vulkan/draw/VertexFetchShaderDrawParametersUint8.vert";
            addDrawCase(group.get(), uint8Spec, TEST_FLAG_INDEXED | TEST_FLAG_INDEX_UINT8);
            addDrawCase(group.get(), uint8Spec, TEST_FLAG_INDEXED | TEST_FLAG_INDIRECT | TEST_FLAG_INDEX_UINT8);
            addChild(group.release());
        }

        // limit number of repeated tests just to primary command buffers
        if (!m_groupParams->useSecondaryCmdBuffer)
        {
            testSpec.flags                           = TEST_FLAG_BASE_VERT_ONLY;
            testSpec.shaders[glu::SHADERTYPE_VERTEX] = "vulkan/draw/VertexFetchShaderDrawParametersBaseVert.vert";
            addChild(constructTestGroup("base_vertex_only", getTestContext(), testSpec).release());
        }
    }
    {
        DrawTest::TestSpec testSpec(m_groupParams);
        testSpec.shaders[glu::SHADERTYPE_VERTEX]   = "vulkan/draw/VertexFetchShaderDrawParameters.vert";
        testSpec.shaders[glu::SHADERTYPE_FRAGMENT] = "vulkan/draw/VertexFetch.frag";
        testSpec.topology                          = vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        testSpec.flags                             = TEST_FLAG_INSTANCED;

        auto constructTestGroup = [](const char *name, tcu::TestContext &tc, const DrawTest::TestSpec &ts)
        {
            de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(tc, name));
            addDrawCase(group.get(), ts, 0);
            addDrawCase(group.get(), ts, TEST_FLAG_INDEXED);
            addDrawCase(group.get(), ts, TEST_FLAG_INDIRECT);
            addDrawCase(group.get(), ts, TEST_FLAG_INDIRECT | TEST_FLAG_FIRST_INSTANCE);
            addDrawCase(group.get(), ts, TEST_FLAG_INDEXED | TEST_FLAG_INDIRECT);
            addDrawCase(group.get(), ts, TEST_FLAG_INDEXED | TEST_FLAG_INDIRECT | TEST_FLAG_FIRST_INSTANCE);
            return group;
        };

        {
            auto group = constructTestGroup("base_instance", getTestContext(), testSpec);

            auto uint8Spec                            = testSpec;
            uint8Spec.shaders[glu::SHADERTYPE_VERTEX] = "vulkan/draw/VertexFetchShaderDrawParametersUint8.vert";
            addDrawCase(group.get(), uint8Spec,
                        TEST_FLAG_INDEXED | TEST_FLAG_INDIRECT | TEST_FLAG_FIRST_INSTANCE | TEST_FLAG_INDEX_UINT8);
            addChild(group.release());
        }

        // limit number of repeated tests just to primary command buffers
        if (!m_groupParams->useSecondaryCmdBuffer)
        {
            testSpec.flags |= TEST_FLAG_BASE_INST_ONLY;
            testSpec.shaders[glu::SHADERTYPE_VERTEX] = "vulkan/draw/VertexFetchShaderDrawParametersBaseInst.vert";
            addChild(constructTestGroup("base_instance_only", getTestContext(), testSpec).release());
        }
    }
    {
        DrawTest::TestSpec testSpec(m_groupParams);
        testSpec.shaders[glu::SHADERTYPE_VERTEX]   = "vulkan/draw/VertexFetchShaderDrawParametersDrawIndex.vert";
        testSpec.shaders[glu::SHADERTYPE_FRAGMENT] = "vulkan/draw/VertexFetch.frag";
        testSpec.topology                          = vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        testSpec.flags                             = TEST_FLAG_INDIRECT | TEST_FLAG_MULTIDRAW;

        de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(getTestContext(), "draw_index"));
        addDrawCase(group.get(), testSpec, 0);
        addDrawCase(group.get(), testSpec, TEST_FLAG_INSTANCED);
        addDrawCase(group.get(), testSpec, TEST_FLAG_INDEXED);
        addDrawCase(group.get(), testSpec, TEST_FLAG_INDEXED | TEST_FLAG_INSTANCED);

        auto uint8Spec                            = testSpec;
        uint8Spec.shaders[glu::SHADERTYPE_VERTEX] = "vulkan/draw/VertexFetchShaderDrawParametersDrawIndexUint8.vert";
        addDrawCase(group.get(), uint8Spec, TEST_FLAG_INDEXED | TEST_FLAG_INSTANCED | TEST_FLAG_INDEX_UINT8);
        addChild(group.release());
    }
}

} // namespace vkt::Draw
