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
 * \brief Synchronization of compressed image copies with other commands on transfer queues
 *//*--------------------------------------------------------------------*/
#include "vktApiCopyTransferQueueCompressedSyncTests.hpp"

#include "vktTestCaseUtil.hpp"
#include "vktTestGroupUtil.hpp"

#include "vkBarrierUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkCmdUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkImageWithMemory.hpp"
#include "vkObjUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkRefUtil.hpp"
#include "vkStrUtil.hpp"
#include "vkTypeUtil.hpp"

#include "tcuCompressedTexture.hpp"
#include "tcuImageCompare.hpp"
#include "tcuTestLog.hpp"
#include "tcuTexture.hpp"

#include "deString.h"
#include "deRandom.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace vkt
{

namespace api
{

namespace
{

using namespace vk;

// TEST MECHANISM:
//
// Some implementations cannot run every copy on the hardware engine behind transfer queues. For example, RADV cannot
// use SDMA to write images in emulated compressed formats (ETC2 and ASTC on hardware without native support), so it
// runs those copies with compute shaders on an internal compute queue and synchronizes it with SDMA. These tests record
// a copy that writes a compressed image next to other transfer commands accessing the same resources, with barriers in
// between, all in a single command buffer on a transfer-only queue, so the implementation has to honor the barriers
// across its internal queues.
//
// Write-after-read hazards on the copy source (war_fill, war_update, war_copy, war_image):
//
//     vkCmdCopyBufferToImage(srcBuffer -> image)            // Or vkCmdCopyImage(uncompressedImage -> image).
//     barrier(COPY -> CLEAR or COPY, execution only)
//     vkCmdFillBuffer / vkCmdUpdateBuffer / vkCmdCopyBuffer(srcBuffer)
//                                                           // Or vkCmdCopyBufferToImage(uncompressedImage).
//     barrier(COPY -> COPY, image TRANSFER_DST_OPTIMAL -> TRANSFER_SRC_OPTIMAL)
//     vkCmdCopyImageToBuffer(image -> dstBuffer)
//     verify dstBuffer contains the original blocks
//
// Write-after-read hazard on the compressed image (war_dst_image), with the original blocks copied to the image in the
// preparation submission:
//
//     vkCmdCopyImageToBuffer(image -> dstBuffer)
//     barrier(COPY -> COPY, 0 -> TRANSFER_WRITE, image TRANSFER_SRC_OPTIMAL -> TRANSFER_DST_OPTIMAL)
//     vkCmdCopyBufferToImage(newBlocksBuffer -> image)  // New blocks.
//     verify dstBuffer contains the original blocks
//
// Read-after-write hazards on the copy source (raw_*):
//
//     vkCmdCopyBuffer / vkCmdUpdateBuffer(srcBuffer)  // New blocks.
//     barrier(COPY or CLEAR -> COPY, TRANSFER_WRITE -> TRANSFER_READ)
//     vkCmdCopyBufferToImage(srcBuffer -> image)
//     barrier(COPY -> COPY, image TRANSFER_DST_OPTIMAL -> TRANSFER_SRC_OPTIMAL)
//     vkCmdCopyImageToBuffer(image -> dstBuffer)
//     verify dstBuffer contains the new blocks
//
// Image contents are valid blocks that decode to a single color each (ASTC void-extent blocks, ETC2 planar mode), and
// the result is compared byte by byte. In the war_image case, the copy source is an uncompressed image with a
// size-compatible format holding the same bytes.
//
// Variants:
//
//     - Format: ETC2 with 64-bit and 128-bit blocks, ASTC.
//     - Hazard: see above.
//     - Barrier style: exact stages (COPY or CLEAR) with synchronization2, ALL_TRANSFER with synchronization2,
//       ALL_COMMANDS with synchronization2, or TRANSFER with vkCmdPipelineBarrier. Every barrier in the test command
//       buffer uses the same style.

enum class Hazard
{
    WarFill = 0, // vkCmdFillBuffer overwrites the source buffer after the copy.
    WarUpdate,   // vkCmdUpdateBuffer overwrites the source buffer after the copy.
    WarCopy,     // vkCmdCopyBuffer overwrites the source buffer after the copy.
    WarImage,    // The copy is image to image, and vkCmdCopyBufferToImage overwrites the uncompressed source image.
    WarDstImage, // vkCmdCopyImageToBuffer reads the compressed image before the copy overwrites it.
    RawCopy,     // vkCmdCopyBuffer writes the source buffer before the copy.
    RawUpdate,   // vkCmdUpdateBuffer writes the source buffer before the copy.
};

enum class BarrierStyle
{
    Exact = 0,   // Synchronization2 with COPY or CLEAR stages.
    AllTransfer, // Synchronization2 with ALL_TRANSFER.
    AllCommands, // Synchronization2 with ALL_COMMANDS.
    Sync1,       // vkCmdPipelineBarrier with TRANSFER.
};

// Kind of command on each side of a barrier, mapped to stages depending on the barrier style.
enum class Op
{
    None = 0, // Nothing (start of the first synchronization scope).
    Copy,     // Copy commands.
    Clear,    // vkCmdFillBuffer and vkCmdUpdateBuffer.
    Host,     // Host reads.
};

struct TransferSyncParams
{
    VkFormat format; // Compressed format.
    Hazard hazard;
    BarrierStyle barrierStyle;

    bool isWar() const
    {
        return (hazard == Hazard::WarFill || hazard == Hazard::WarUpdate || hazard == Hazard::WarCopy ||
                hazard == Hazard::WarImage || hazard == Hazard::WarDstImage);
    }

    bool needsSync2() const
    {
        return (barrierStyle != BarrierStyle::Sync1);
    }

    uint32_t getSeed() const
    {
        uint32_t seed = 0u;
        seed          = seed * 31u + deMemoryHash(&format, sizeof(format));
        seed          = seed * 31u + deMemoryHash(&hazard, sizeof(hazard));
        seed          = seed * 31u + deMemoryHash(&barrierStyle, sizeof(barrierStyle));
        return seed;
    }

    tcu::CompressedTexFormat getCompressedFormat() const
    {
        return mapVkCompressedFormat(format);
    }

    // Large enough for copies to take a while, and a multiple of every block size used here.
    VkExtent3D getExtent() const
    {
        return makeExtent3D(1024u, 1024u, 1u);
    }

    tcu::UVec2 getBlockCount() const
    {
        const auto blockExtent = tcu::getBlockPixelSize(getCompressedFormat());
        const auto extent      = getExtent();

        DE_ASSERT(extent.width % static_cast<uint32_t>(blockExtent.x()) == 0u);
        DE_ASSERT(extent.height % static_cast<uint32_t>(blockExtent.y()) == 0u);

        return tcu::UVec2(extent.width / static_cast<uint32_t>(blockExtent.x()),
                          extent.height / static_cast<uint32_t>(blockExtent.y()));
    }

    uint32_t getBlockSize() const
    {
        return static_cast<uint32_t>(tcu::getBlockSize(getCompressedFormat()));
    }

    VkDeviceSize getDataSize() const
    {
        const auto blockCount = getBlockCount();
        return static_cast<VkDeviceSize>(blockCount.x()) * blockCount.y() * getBlockSize();
    }

    // Uncompressed format with the same texel block size, for the source image in the war_image case.
    VkFormat getUncompressedFormat() const
    {
        const auto blockSize = getBlockSize();
        if (blockSize == 8u)
            return VK_FORMAT_R32G32_UINT;
        DE_ASSERT(blockSize == 16u);
        return VK_FORMAT_R32G32B32A32_UINT;
    }

    std::unique_ptr<VkImageCreateInfo> getImageCreateInfo() const
    {
        auto createInfo           = std::make_unique<VkImageCreateInfo>(initVulkanStructure());
        createInfo->imageType     = VK_IMAGE_TYPE_2D;
        createInfo->format        = format;
        createInfo->extent        = getExtent();
        createInfo->mipLevels     = 1u;
        createInfo->arrayLayers   = 1u;
        createInfo->samples       = VK_SAMPLE_COUNT_1_BIT;
        createInfo->tiling        = VK_IMAGE_TILING_OPTIMAL;
        createInfo->usage         = (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        createInfo->sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
        createInfo->initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        return createInfo;
    }

    // One texel per block of the compressed image.
    std::unique_ptr<VkImageCreateInfo> getUncompressedImageCreateInfo() const
    {
        const auto blockCount = getBlockCount();

        auto createInfo    = getImageCreateInfo();
        createInfo->format = getUncompressedFormat();
        createInfo->extent = makeExtent3D(blockCount.x(), blockCount.y(), 1u);
        return createInfo;
    }
};

using TransferSyncParamsPtr = std::shared_ptr<const TransferSyncParams>;

void checkFormatSupport(Context &context, const VkImageCreateInfo &createInfo)
{
    const auto ctx            = context.getContextCommonData();
    const auto formatFeatures = (VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT);
    const auto formatProps    = getPhysicalDeviceFormatProperties(ctx.vki, ctx.physicalDevice, createInfo.format);

    if ((formatProps.optimalTilingFeatures & formatFeatures) != formatFeatures)
        TCU_THROW(NotSupportedError, getFormatName(createInfo.format) + std::string(" does not support transfers"));

    VkImageFormatProperties imageFormatProps;
    const auto result = ctx.vki.getPhysicalDeviceImageFormatProperties(
        ctx.physicalDevice, createInfo.format, createInfo.imageType, createInfo.tiling, createInfo.usage,
        createInfo.flags, &imageFormatProps);

    if (result == VK_ERROR_FORMAT_NOT_SUPPORTED)
        TCU_THROW(NotSupportedError, getFormatName(createInfo.format) + std::string(" not supported for this usage"));
    VK_CHECK(result);
}

void checkSupport(Context &context, TransferSyncParamsPtr params)
{
    context.getTransferQueue(); // Throws NotSupportedError if there is no transfer-only queue family.

    if (params->needsSync2())
        context.requireDeviceFunctionality("VK_KHR_synchronization2");

    // The image extent is a multiple of every block size, so whole-image copies are always valid regardless of the
    // queue family's minImageTransferGranularity.
    checkFormatSupport(context, *params->getImageCreateInfo());
    if (params->hazard == Hazard::WarImage)
        checkFormatSupport(context, *params->getUncompressedImageCreateInfo());
}

VkPipelineStageFlags2 getStages2(BarrierStyle style, Op op)
{
    if (op == Op::None)
        return VK_PIPELINE_STAGE_2_NONE;
    if (op == Op::Host)
        return VK_PIPELINE_STAGE_2_HOST_BIT;

    switch (style)
    {
    case BarrierStyle::Exact:
        return ((op == Op::Copy) ? VK_PIPELINE_STAGE_2_COPY_BIT : VK_PIPELINE_STAGE_2_CLEAR_BIT);
    case BarrierStyle::AllTransfer:
        return VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    case BarrierStyle::AllCommands:
        return VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    default:
        DE_ASSERT(false);
        break;
    }
    return VK_PIPELINE_STAGE_2_NONE;
}

VkPipelineStageFlags getStages1(Op op, bool src)
{
    if (op == Op::None)
        return (src ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    if (op == Op::Host)
        return VK_PIPELINE_STAGE_HOST_BIT;
    return VK_PIPELINE_STAGE_TRANSFER_BIT;
}

// Optional image layout transition in a barrier.
struct ImageTransition
{
    VkImage image;
    VkImageLayout oldLayout;
    VkImageLayout newLayout;
};

// Records a barrier with a global memory barrier (just an execution dependency if both access masks are empty) and
// optional image layout transitions, using the given style.
void recordBarrier(const DeviceInterface &vkd, VkCommandBuffer cmdBuffer, BarrierStyle style, Op srcOp, Op dstOp,
                   VkAccessFlags2 srcAccess, VkAccessFlags2 dstAccess,
                   const std::vector<ImageTransition> &transitions = std::vector<ImageTransition>())
{
    const auto colorSRR = makeDefaultImageSubresourceRange();

    if (style == BarrierStyle::Sync1)
    {
        // The access flags used here have the same values in both versions.
        const auto srcAccess1 = static_cast<VkAccessFlags>(srcAccess);
        const auto dstAccess1 = static_cast<VkAccessFlags>(dstAccess);
        const auto memBarrier = makeMemoryBarrier(srcAccess1, dstAccess1);

        std::vector<VkImageMemoryBarrier> imageBarriers;
        imageBarriers.reserve(transitions.size());
        for (const auto &transition : transitions)
            imageBarriers.push_back(makeImageMemoryBarrier(srcAccess1, dstAccess1, transition.oldLayout,
                                                           transition.newLayout, transition.image, colorSRR));

        vkd.cmdPipelineBarrier(cmdBuffer, getStages1(srcOp, true), getStages1(dstOp, false), 0u, 1u, &memBarrier, 0u,
                               nullptr, de::sizeU32(imageBarriers), de::dataOrNull(imageBarriers));
    }
    else
    {
        const auto srcStages  = getStages2(style, srcOp);
        const auto dstStages  = getStages2(style, dstOp);
        const auto memBarrier = makeMemoryBarrier2(srcStages, srcAccess, dstStages, dstAccess);

        std::vector<VkImageMemoryBarrier2> imageBarriers;
        imageBarriers.reserve(transitions.size());
        for (const auto &transition : transitions)
            imageBarriers.push_back(makeImageMemoryBarrier2(srcStages, srcAccess, dstStages, dstAccess,
                                                            transition.oldLayout, transition.newLayout,
                                                            transition.image, colorSRR));

        VkDependencyInfo depInfo        = initVulkanStructure();
        depInfo.memoryBarrierCount      = 1u;
        depInfo.pMemoryBarriers         = &memBarrier;
        depInfo.imageMemoryBarrierCount = de::sizeU32(imageBarriers);
        depInfo.pImageMemoryBarriers    = de::dataOrNull(imageBarriers);

#ifndef CTS_USES_VULKANSC
        vkd.cmdPipelineBarrier2(cmdBuffer, &depInfo);
#else
        vkd.cmdPipelineBarrier2KHR(cmdBuffer, &depInfo);
#endif // CTS_USES_VULKANSC
    }
}

// Pseudorandom valid blocks that decode to a single color each.
std::vector<uint8_t> makeBlocks(const TransferSyncParams &params, de::Random &rnd)
{
    const auto dataSize  = static_cast<size_t>(params.getDataSize());
    const auto blockSize = static_cast<size_t>(params.getBlockSize());
    DE_ASSERT(dataSize % blockSize == 0u);
    std::vector<uint8_t> data(dataSize);

    for (size_t offset = 0; offset < dataSize; offset += blockSize)
    {
        const auto block = makeSolidCompressedBlock(params.format, rnd);
        std::memcpy(&data[offset], block.data(), blockSize);
    }

    return data;
}

// Writes the data with vkCmdUpdateBuffer in chunks of the maximum size.
void recordUpdates(const DeviceInterface &vkd, VkCommandBuffer cmdBuffer, VkBuffer buffer,
                   const std::vector<uint8_t> &data)
{
    constexpr size_t kMaxUpdateSize = 65536u;

    for (size_t offset = 0; offset < data.size(); offset += kMaxUpdateSize)
    {
        const auto size = std::min(kMaxUpdateSize, data.size() - offset);
        vkd.cmdUpdateBuffer(cmdBuffer, buffer, static_cast<VkDeviceSize>(offset), static_cast<VkDeviceSize>(size),
                            &data[offset]);
    }
}

// Compares the blocks byte by byte. On failure (or with --deqp-log-all-images), logs the decoded images. Decoded images
// get an opaque alpha channel so the logged images are easy to read: the bytes are what decides the result.
void verifyResults(tcu::TestLog &log, const TransferSyncParams &params, const std::vector<uint8_t> &expected,
                   const std::vector<uint8_t> &result)
{
    DE_ASSERT(expected.size() == result.size());

    const bool bytesMatch = (std::memcmp(expected.data(), result.data(), expected.size()) == 0);

    if (!bytesMatch || log.logAllImages())
    {
        if (!bytesMatch)
        {
            const auto blockSize  = static_cast<size_t>(params.getBlockSize());
            const auto blockCount = expected.size() / blockSize;
            size_t badBlocks      = 0u;

            for (size_t i = 0; i < blockCount; ++i)
            {
                if (std::memcmp(&expected[i * blockSize], &result[i * blockSize], blockSize) != 0)
                    ++badBlocks;
            }

            log << tcu::TestLog::Message << badBlocks << " of " << blockCount << " blocks do not match"
                << tcu::TestLog::EndMessage;
        }

        const auto compressedFormat = params.getCompressedFormat();
        const auto extent           = params.getExtent();
        const auto width            = static_cast<int>(extent.width);
        const auto height           = static_cast<int>(extent.height);
        const tcu::TexDecompressionParams decompressionParams(tcu::TexDecompressionParams::ASTCMODE_LDR);

        const auto decode = [&](const std::vector<uint8_t> &data)
        {
            std::vector<uint8_t> copy(data);
            tcu::CompressedTexture texture(compressedFormat, width, height, 1, std::move(copy));
            auto level =
                std::make_unique<tcu::TextureLevel>(tcu::getUncompressedFormat(compressedFormat), width, height);
            const auto access = level->getAccess();
            texture.decompress(access, decompressionParams);

            if (tcu::hasAlphaChannel(access.getFormat().order))
            {
                for (int y = 0; y < height; ++y)
                    for (int x = 0; x < width; ++x)
                    {
                        auto color = access.getPixel(x, y);
                        color.w()  = 1.0f;
                        access.setPixel(color, x, y);
                    }
            }

            return level;
        };

        const auto expectedLevel = decode(expected);
        const auto resultLevel   = decode(result);

        // Zero threshold: decoded colors may match even if the bytes do not, but they will usually show the problem.
        tcu::floatThresholdCompare(log, "Comparison", "Decoded expected and result images", expectedLevel->getAccess(),
                                   resultLevel->getAccess(), tcu::Vec4(0.0f), tcu::COMPARE_LOG_ON_ERROR);
    }

    if (!bytesMatch)
        TCU_FAIL("Unexpected image contents; check log for details --");
}

tcu::TestStatus transferQueueSyncTest(Context &context, TransferSyncParamsPtr params)
{
    const auto ctx         = context.getContextCommonData();
    const auto queue       = context.getTransferQueue();
    const auto queueIndex  = static_cast<uint32_t>(context.getTransferQueueFamilyIndex());
    const auto style       = params->barrierStyle;
    const auto dataSize    = params->getDataSize();
    const auto extent      = params->getExtent();
    const auto colorSRL    = makeDefaultImageSubresourceLayers();
    const auto copyRegion  = makeBufferImageCopy(extent, colorSRL);
    const auto isWar       = params->isWar();
    const auto isWarImage  = (params->hazard == Hazard::WarImage);
    const auto isWarDst    = (params->hazard == Hazard::WarDstImage);
    const auto transferRW  = (VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const uint32_t fillVal = 0u; // Never matches the valid blocks.

    de::Random rnd(params->getSeed());
    const auto originalBlocks = makeBlocks(*params, rnd);
    const auto newBlocks      = makeBlocks(*params, rnd);

    // In the read-after-write cases, the source buffer starts with the original blocks and the new blocks are written
    // to it in the command buffer. In the write-after-read cases, the original blocks are copied first and the source
    // buffer (or uncompressed image) is overwritten later, or the image is read back first and overwritten later.
    const auto &expectedBlocks = (isWar ? originalBlocks : newBlocks);

    const auto srcUsage = (VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    BufferWithMemory srcBuffer(ctx.vkd, ctx.device, ctx.allocator, makeBufferCreateInfo(dataSize, srcUsage),
                               HostIntent::W);
    BufferWithMemory dstBuffer(ctx.vkd, ctx.device, ctx.allocator,
                               makeBufferCreateInfo(dataSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT), HostIntent::R);

    // Holds the new blocks, used as a copy source.
    std::unique_ptr<BufferWithMemory> newBlocksBuffer;
    if (params->hazard == Hazard::WarCopy || params->hazard == Hazard::WarImage || params->hazard == Hazard::RawCopy ||
        isWarDst)
    {
        newBlocksBuffer = std::make_unique<BufferWithMemory>(
            ctx.vkd, ctx.device, ctx.allocator, makeBufferCreateInfo(dataSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT),
            HostIntent::W);
        newBlocksBuffer->writeData(newBlocks.data(), newBlocks.size());
    }

    srcBuffer.writeData(originalBlocks.data(), originalBlocks.size());

    const auto imageCreateInfo = params->getImageCreateInfo();
    ImageWithMemory image(ctx.vkd, ctx.device, ctx.allocator, *imageCreateInfo, MemoryRequirement::Any);

    // Only used in the war_image case. Its extent is also the extent of every copy involving it, in texels of the
    // uncompressed image (see VkImageCopy).
    const auto uncompressedCreateInfo = params->getUncompressedImageCreateInfo();
    const auto uncompressedRegion     = makeBufferImageCopy(uncompressedCreateInfo->extent, colorSRL);

    std::unique_ptr<ImageWithMemory> uncompressedImage;
    if (isWarImage)
        uncompressedImage = std::make_unique<ImageWithMemory>(ctx.vkd, ctx.device, ctx.allocator,
                                                              *uncompressedCreateInfo, MemoryRequirement::Any);

    const auto cmdPool         = makeCommandPool(ctx.vkd, ctx.device, queueIndex);
    const auto prepCmdBuffer   = allocateCommandBuffer(ctx.vkd, ctx.device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    const auto testCmdBuffer   = allocateCommandBuffer(ctx.vkd, ctx.device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    const auto uncompressedLay = VK_IMAGE_LAYOUT_GENERAL; // Avoids layout transitions in the tested barrier.

    // Preparation in a separate submission, so the test command buffer contains only the tested sequence. The final
    // barrier covers the commands in the test command buffer, which come later in submission order.
    {
        const auto cmdBuffer = *prepCmdBuffer;
        beginCommandBuffer(ctx.vkd, cmdBuffer);

        std::vector<ImageTransition> transitions;
        transitions.push_back(ImageTransition{*image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL});
        if (isWarImage)
            transitions.push_back(
                ImageTransition{uncompressedImage->get(), VK_IMAGE_LAYOUT_UNDEFINED, uncompressedLay});

        recordBarrier(ctx.vkd, cmdBuffer, style, Op::None, Op::Copy, 0u, transferRW, transitions);

        if (isWarImage)
        {
            // The uncompressed image holds the original blocks, one texel per block.
            ctx.vkd.cmdCopyBufferToImage(cmdBuffer, *srcBuffer, uncompressedImage->get(), uncompressedLay, 1u,
                                         &uncompressedRegion);
        }

        // The image holds the original blocks before the readback in the test command buffer.
        std::vector<ImageTransition> finalTransitions;
        if (isWarDst)
        {
            ctx.vkd.cmdCopyBufferToImage(cmdBuffer, *srcBuffer, *image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u,
                                         &copyRegion);
            finalTransitions.push_back(
                ImageTransition{*image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL});
        }

        recordBarrier(ctx.vkd, cmdBuffer, style, Op::Copy, Op::Copy, transferRW, transferRW, finalTransitions);

        endCommandBuffer(ctx.vkd, cmdBuffer);
        submitCommandsAndWait(ctx.vkd, ctx.device, queue, cmdBuffer);
    }

    {
        const auto cmdBuffer = *testCmdBuffer;
        beginCommandBuffer(ctx.vkd, cmdBuffer);

        if (isWarDst)
        {
            ctx.vkd.cmdCopyImageToBuffer(cmdBuffer, *image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *dstBuffer, 1u,
                                         &copyRegion);

            // Write-after-read on the image: no source access is needed, but the layout change is a write the copy
            // must see.
            recordBarrier(ctx.vkd, cmdBuffer, style, Op::Copy, Op::Copy, 0u, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          std::vector<ImageTransition>{ImageTransition{*image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL}});

            // Tested copy.
            ctx.vkd.cmdCopyBufferToImage(cmdBuffer, newBlocksBuffer->get(), *image,
                                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &copyRegion);
        }
        else
        {
            if (isWar)
            {
                // Tested copy.
                if (isWarImage)
                {
                    const VkImageCopy imageCopy = {
                        colorSRL,                       // VkImageSubresourceLayers srcSubresource;
                        makeOffset3D(0, 0, 0),          // VkOffset3D srcOffset;
                        colorSRL,                       // VkImageSubresourceLayers dstSubresource;
                        makeOffset3D(0, 0, 0),          // VkOffset3D dstOffset;
                        uncompressedCreateInfo->extent, // VkExtent3D extent;
                    };
                    ctx.vkd.cmdCopyImage(cmdBuffer, uncompressedImage->get(), uncompressedLay, *image,
                                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &imageCopy);
                }
                else
                {
                    ctx.vkd.cmdCopyBufferToImage(cmdBuffer, *srcBuffer, *image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                                 1u, &copyRegion);
                }

                // Write-after-read: an execution dependency is enough.
                const auto writeOp =
                    ((params->hazard == Hazard::WarFill || params->hazard == Hazard::WarUpdate) ? Op::Clear : Op::Copy);
                recordBarrier(ctx.vkd, cmdBuffer, style, Op::Copy, writeOp, 0u, 0u);

                switch (params->hazard)
                {
                case Hazard::WarFill:
                    ctx.vkd.cmdFillBuffer(cmdBuffer, *srcBuffer, 0ull, VK_WHOLE_SIZE, fillVal);
                    break;
                case Hazard::WarUpdate:
                    recordUpdates(ctx.vkd, cmdBuffer, *srcBuffer, newBlocks);
                    break;
                case Hazard::WarCopy:
                {
                    const auto bufferCopy = makeBufferCopy(0ull, 0ull, dataSize);
                    ctx.vkd.cmdCopyBuffer(cmdBuffer, newBlocksBuffer->get(), *srcBuffer, 1u, &bufferCopy);
                    break;
                }
                case Hazard::WarImage:
                {
                    ctx.vkd.cmdCopyBufferToImage(cmdBuffer, newBlocksBuffer->get(), uncompressedImage->get(),
                                                 uncompressedLay, 1u, &uncompressedRegion);
                    break;
                }
                default:
                    DE_ASSERT(false);
                    break;
                }
            }
            else
            {
                Op writeOp = Op::None;
                switch (params->hazard)
                {
                case Hazard::RawCopy:
                {
                    const auto bufferCopy = makeBufferCopy(0ull, 0ull, dataSize);
                    ctx.vkd.cmdCopyBuffer(cmdBuffer, newBlocksBuffer->get(), *srcBuffer, 1u, &bufferCopy);
                    writeOp = Op::Copy;
                    break;
                }
                case Hazard::RawUpdate:
                    recordUpdates(ctx.vkd, cmdBuffer, *srcBuffer, newBlocks);
                    writeOp = Op::Clear;
                    break;
                default:
                    DE_ASSERT(false);
                    break;
                }

                recordBarrier(ctx.vkd, cmdBuffer, style, writeOp, Op::Copy, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                              VK_ACCESS_2_TRANSFER_READ_BIT);

                // Tested copy.
                ctx.vkd.cmdCopyBufferToImage(cmdBuffer, *srcBuffer, *image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u,
                                             &copyRegion);
            }

            recordBarrier(ctx.vkd, cmdBuffer, style, Op::Copy, Op::Copy, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          VK_ACCESS_2_TRANSFER_READ_BIT,
                          std::vector<ImageTransition>{ImageTransition{*image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                                                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL}});

            ctx.vkd.cmdCopyImageToBuffer(cmdBuffer, *image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *dstBuffer, 1u,
                                         &copyRegion);
        }

        recordBarrier(ctx.vkd, cmdBuffer, style, Op::Copy, Op::Host, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_ACCESS_2_HOST_READ_BIT);

        endCommandBuffer(ctx.vkd, cmdBuffer);
        submitCommandsAndWait(ctx.vkd, ctx.device, queue, cmdBuffer);
    }

    std::vector<uint8_t> result(static_cast<size_t>(dataSize));
    dstBuffer.readData(result.data(), result.size());

    verifyResults(context.getTestContext().getLog(), *params, expectedBlocks, result);
    return tcu::TestStatus::pass("Pass");
}

} // namespace

tcu::TestCaseGroup *createCopyTransferQueueCompressedSyncTests(tcu::TestContext &testCtx)
{
    return createTestGroup2(
        testCtx, "transfer_queue_compressed_sync",
        [](tcu::TestCaseGroup *mainGroup)
        {
            const std::vector<VkFormat> formats{
                VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK,
                VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK,
                VK_FORMAT_ASTC_4x4_UNORM_BLOCK,
            };

            struct HazardCase
            {
                Hazard hazard;
                const char *name;
            };

            // Shared with the delayed creation lambdas below, which capture only the pointer. Local C arrays can't
            // be captured by copy in MSVC (C3478).
            using HazardCaseArray  = std::array<HazardCase, 7>;
            const auto hazardCases = std::make_shared<const HazardCaseArray>(HazardCaseArray{
                HazardCase{Hazard::WarFill, "war_fill"},
                HazardCase{Hazard::WarUpdate, "war_update"},
                HazardCase{Hazard::WarCopy, "war_copy"},
                HazardCase{Hazard::WarImage, "war_image"},
                HazardCase{Hazard::WarDstImage, "war_dst_image"},
                HazardCase{Hazard::RawCopy, "raw_copy"},
                HazardCase{Hazard::RawUpdate, "raw_update"},
            });

            struct BarrierCase
            {
                BarrierStyle style;
                const char *name;
            };

            using BarrierCaseArray  = std::array<BarrierCase, 4>;
            const auto barrierCases = std::make_shared<const BarrierCaseArray>(BarrierCaseArray{
                BarrierCase{BarrierStyle::Exact, "exact_stages"},
                BarrierCase{BarrierStyle::AllTransfer, "all_transfer"},
                BarrierCase{BarrierStyle::AllCommands, "all_commands"},
                BarrierCase{BarrierStyle::Sync1, "sync1_transfer"},
            });

            for (const auto format : formats)
            {
                addTestGroup2(mainGroup, getFormatSimpleName(format),
                              [=](tcu::TestCaseGroup *formatGroup)
                              {
                                  for (const auto &hazardCase : *hazardCases)
                                  {
                                      addTestGroup2(formatGroup, hazardCase.name,
                                                    [=](tcu::TestCaseGroup *hazardGroup)
                                                    {
                                                        for (const auto &barrierCase : *barrierCases)
                                                        {
                                                            const TransferSyncParamsPtr params(new TransferSyncParams{
                                                                format,
                                                                hazardCase.hazard,
                                                                barrierCase.style,
                                                            });
                                                            addFunctionCase(hazardGroup, barrierCase.name, checkSupport,
                                                                            transferQueueSyncTest, params);
                                                        }
                                                    });
                                  }
                              });
            }
        });
}

} // namespace api
} // namespace vkt
