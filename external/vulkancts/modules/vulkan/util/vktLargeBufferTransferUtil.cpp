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
 * \brief Large (1 and 2 GiB) buffer copy and fill tests
 *//*--------------------------------------------------------------------*/

#include "vktLargeBufferTransferUtil.hpp"
#include "vktTestCase.hpp"
#include "vktTestCaseUtil.hpp"

#include "vkBarrierUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkCmdUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkRefUtil.hpp"
#include "vkStrUtil.hpp"
#include "vkTypeUtil.hpp"

#include "tcuFormatUtil.hpp"

#include "deRandom.hpp"
#include "deSTLUtil.hpp"
#include "deString.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace vkt
{
namespace LargeBufferTransfer
{

namespace
{

using namespace vk;

// TEST MECHANISM:
//
// Copy or fill about 1 or 2 GiB of buffer memory with a single command, on the universal queue or on a transfer-only
// queue, with the buffers placed in host-visible memory that is not device-local ("host", e.g. system memory on a
// discrete GPU) or in device-local memory that is not host-visible ("device", e.g. video memory on a discrete GPU).
// Implementations often split large transfers into several hardware packets or dispatches, and mistakes in the split
// (overflows, wrong offsets, missing pieces) or hardware bugs with large packets only show up with sizes like these.
// Copies cover all 4 combinations of source and destination memory.
//
// Verifying 2 GiB of data on the host would dominate the run time, so only sampled ranges are checked:
//
// - By default, the transfer covers [0, transferSize) of both buffers. The source buffer holds exactly the transferred
//   bytes, and the destination buffer has kMargin more bytes after the transferred range, which must not be touched.
//   Some hardware only fails when the copy starts at offset 0 of both buffers and reads a whole source buffer of
//   exactly 1 GiB. The "offset" variants start the transfer at kSrcOffset in the source buffer and at kDstOffset in
//   the destination buffer instead, with kMargin untouched bytes before and after the destination range, and the
//   source buffer as big as the destination one.
// - Sampled ranges are kChunkSize bytes long: one at a pseudorandom position inside each kSlotSize slot of the
//   transfer, one at each end of the transfer, and ones straddling every power-of-two boundary from kSlotSize up,
//   both relative to the start of the transfer and relative to the start of each buffer.
// - Setup, on the universal queue: copies from small staging buffers written by the host store a pattern in each
//   sampled range of the source buffer (a hash of each dword's offset in the source buffer, see getPatternValue()),
//   and store kSentinel in the margins and in each sampled range of the destination buffer. The rest of both buffers
//   is never initialized.
// - Tested command, on the tested queue:
//     vkCmdCopyBuffer(src, dst, {srcOffset, dstOffset, transferSize})     or vkCmdCopyMemoryKHR
//     vkCmdFillBuffer(dst, dstOffset, transferSize, kFillValue)          or vkCmdFillMemoryKHR
// - Readback, on the universal queue: the margins and the sampled ranges of the destination buffer are copied to a
//   staging buffer and checked on the host. The margins must still hold kSentinel. For copies, each sampled range
//   must hold the pattern of the matching source range, so data from the wrong source offset is caught; in the
//   "offset" variants kSrcOffset != kDstOffset, so mixing up the two offsets is caught too. For fills, each sampled
//   range must hold kFillValue. Any kSentinel left in a sampled range means the command did not write that part.
//
// With a sampled range in every kSlotSize slot, a missing piece of the transfer larger than 2 * kSlotSize is always
// caught, wherever the implementation splits the transfer. The pattern is a hash of the source byte offset, so data
// copied from or to the wrong place is caught as well.
//
// Sizes: for "1 GiB" the transfer is exactly 1 GiB and the destination buffer is 1 GiB plus the margins, unless that
// exceeds maxMemoryAllocationSize or maxBufferSize (both may be exactly 1 GiB): the destination buffer is then as large
// as those limits allow, and the transfer shrinks accordingly. For "2 GiB" the destination buffer is exactly 2 GiB
// (some implementations have maxMemoryAllocationSize = 2^31) and the transfer is 2 GiB minus the margins. See
// getLayout().
//
// Each large buffer normally gets a dedicated allocation (VkMemoryDedicatedAllocateInfo). The "non_dedicated" variants
// use a plain allocation of the same size instead, and the "suballocated" variants bind each buffer at a nonzero offset
// (kSuballocationOffset, rounded up to the required alignment) inside a bigger plain allocation.
//
// Variants:
// - Operation: copy or fill.
// - Size: 1 or 2 GiB.
// - Memory kind of the source (copies only) and of the destination: host or device. Host-visible sources prefer
//   non-cached (write-combined) memory, like upload staging buffers, and host-visible destinations prefer cached
//   memory, like readback buffers, so both paths are covered. If there is no memory type with the preferred
//   properties (e.g. on UMA devices every type is device-local), the closest one is used (see
//   getMemoryPreferences()), and the choice is logged.
// - Queue: universal or transfer-only (passed by the caller).
// - Classic commands or VK_KHR_device_address_commands ones (passed by the caller).
// - Only for 1 GiB with classic commands: the "offset", "non_dedicated" and "suballocated" variants described above.
//
// The buffers use concurrent sharing between the universal and the tested queue families, and each submission is waited
// on with a fence before the next one, so no ownership transfers or semaphores are needed. Cases are NotSupported if a
// 2 GiB buffer exceeds maxMemoryAllocationSize or maxBufferSize, if the buffers allocated from a heap need more than
// half its size, or if buffer creation or allocations fail with out-of-memory errors. The cases are not registered for
// Vulkan SC, which cannot free memory.

constexpr VkDeviceSize kMiB       = 1024ull * 1024ull;
constexpr VkDeviceSize kGiB       = 1024ull * kMiB;
constexpr VkDeviceSize kMargin    = 4096ull; // Untouched bytes around the transferred range in the destination buffer.
constexpr VkDeviceSize kDstOffset = kMargin; // Destination range offset in the "offset" variants.
constexpr VkDeviceSize kSrcOffset = kMargin / 2u;               // Source range offset in the "offset" variants.
constexpr VkDeviceSize kSuballocationOffset = 64ull * 1024ull;  // Minimum bind offset in the "suballocated" variants.
constexpr VkDeviceSize kChunkSize           = 256ull;           // Size of each sampled range.
constexpr VkDeviceSize kDwordSize           = sizeof(uint32_t); // Fill values, pattern values and sentinels are dwords.
constexpr VkDeviceSize kSlotSize            = kMiB; // Transfer slot size for the pseudorandom sampled ranges.
constexpr uint32_t kSentinel                = 0xC0DEC0DEu;
constexpr uint32_t kFillValue               = 0xF111F111u;
constexpr size_t kMaxLoggedErrors           = 16u;

enum class MemoryKind
{
    HOST = 0, // Host-visible, preferably not device-local. See getMemoryPreferences().
    DEVICE,   // Device-local, preferably not host-visible.
};

const char *getMemoryKindName(MemoryKind kind)
{
    return ((kind == MemoryKind::HOST) ? "host" : "device");
}

enum class Variant
{
    BASE = 0,      // Transfer at offset 0 in both buffers, dedicated allocations.
    OFFSET,        // Transfer at kSrcOffset and kDstOffset, dedicated allocations.
    NON_DEDICATED, // Like BASE, but with plain allocations.
    SUBALLOCATED,  // Like BASE, but each buffer bound at a nonzero offset inside a bigger plain allocation.
};

const char *getVariantSuffix(Variant variant)
{
    switch (variant)
    {
    case Variant::BASE:
        return "";
    case Variant::OFFSET:
        return "_offset";
    case Variant::NON_DEDICATED:
        return "_non_dedicated";
    case Variant::SUBALLOCATED:
        return "_suballocated";
    }
    DE_ASSERT(false);
    return "";
}

struct Params
{
    Operation operation;
    QueueType queueType;
    uint32_t sizeGiB;   // Nominal transfer size: 1 or 2. The actual transfer can be a bit smaller, see getLayout().
    MemoryKind srcKind; // Ignored for fills.
    MemoryKind dstKind;
    bool useAddressCommands;
    Variant variant;

    bool isCopy() const
    {
        return (operation == Operation::COPY);
    }

    bool isDedicated() const
    {
        return (variant == Variant::BASE || variant == Variant::OFFSET);
    }

    // Note: new members must be added here.
    uint32_t getSeed() const
    {
        uint32_t seed = 0u;
        seed          = seed * 31u + deMemoryHash(&operation, sizeof(operation));
        seed          = seed * 31u + deMemoryHash(&queueType, sizeof(queueType));
        seed          = seed * 31u + deMemoryHash(&sizeGiB, sizeof(sizeGiB));
        seed          = seed * 31u + deMemoryHash(&srcKind, sizeof(srcKind));
        seed          = seed * 31u + deMemoryHash(&dstKind, sizeof(dstKind));
        seed          = seed * 31u + deMemoryHash(&useAddressCommands, sizeof(useAddressCommands));
        seed          = seed * 31u + deMemoryHash(&variant, sizeof(variant));
        return seed;
    }
};

using ParamsPtr = std::shared_ptr<const Params>;

// Offsets and sizes used by a case. See the TEST MECHANISM comment.
struct Layout
{
    VkDeviceSize srcOffset;     // Transfer offset in the source buffer.
    VkDeviceSize dstOffset;     // Transfer offset in the destination buffer.
    VkDeviceSize transferSize;  // Bytes copied or filled.
    VkDeviceSize srcBufferSize; // Without offsets, the source buffer holds exactly the transferred bytes.
    VkDeviceSize dstBufferSize; // The transferred range plus the margins.
};

// Computes the layout for the given maximum buffer size (see getBufferSizeLimit()).
Layout getLayout(const Params &params, VkDeviceSize sizeLimit)
{
    const auto useOffsets  = (params.variant == Variant::OFFSET);
    const auto nominalSize = params.sizeGiB * kGiB;

    Layout layout{};
    layout.srcOffset = (useOffsets ? kSrcOffset : 0ull);
    layout.dstOffset = (useOffsets ? kDstOffset : 0ull);

    // The 2 GiB destination buffer stays at exactly 2 GiB: devices that cannot create it do not support the case.
    layout.dstBufferSize =
        ((nominalSize >= 2ull * kGiB) ? nominalSize : std::min(layout.dstOffset + nominalSize + kMargin, sizeLimit));
    layout.transferSize  = layout.dstBufferSize - layout.dstOffset - kMargin;
    layout.srcBufferSize = (useOffsets ? layout.dstBufferSize : layout.transferSize);

    return layout;
}

// Largest buffer size allowed by maxMemoryAllocationSize and maxBufferSize, leaving room for the bind offset in the
// "suballocated" variants, and rounded down to a multiple of kMargin to keep transfer sizes aligned.
VkDeviceSize getBufferSizeLimit(Context &context, const Params &params)
{
    auto limit = context.getMaintenance3Properties().maxMemoryAllocationSize;

    if (params.variant == Variant::SUBALLOCATED)
        limit = ((limit > kSuballocationOffset) ? limit - kSuballocationOffset : 0ull);

#ifndef CTS_USES_VULKANSC
    if (context.isDeviceFunctionalitySupported("VK_KHR_maintenance4"))
        limit = std::min(limit, context.getMaintenance4Properties().maxBufferSize);
#endif // CTS_USES_VULKANSC

    return (limit & ~(kMargin - 1ull));
}

Layout getLayout(Context &context, const Params &params)
{
    return getLayout(params, getBufferSizeLimit(context, params));
}

// Pattern value for the source dword at the given byte offset in the source buffer (splitmix64 finalizer).
uint32_t getPatternValue(uint32_t seed, VkDeviceSize srcOffset)
{
    uint64_t x = (static_cast<uint64_t>(seed) << 32) ^ (srcOffset / kDwordSize);
    x          = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x          = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    x          = x ^ (x >> 31);
    return static_cast<uint32_t>(x);
}

struct Range
{
    VkDeviceSize offset; // Relative to the start of the transfer.
    VkDeviceSize size;
};

// Sampled ranges inside the transfer, sorted and without overlaps. See the TEST MECHANISM comment.
std::vector<Range> getSampledRanges(const Params &params, const Layout &layout)
{
    const auto transferSize = layout.transferSize;
    const auto maxStart     = transferSize - kChunkSize;
    const auto dwordMask    = ~(kDwordSize - 1ull);

    // Power-of-two boundaries are checked relative to the transfer and to the start of each buffer.
    std::vector<VkDeviceSize> transferStartOffsets{0ull};
    for (const auto offset : {layout.dstOffset, layout.srcOffset})
    {
        if (offset > 0ull)
            transferStartOffsets.push_back(offset);
    }

    size_t boundaryCount = 0u;
    for (VkDeviceSize boundary = kSlotSize; boundary < layout.dstBufferSize; boundary *= 2ull)
        ++boundaryCount;

    // Upper bound: both ends, one per slot and one per boundary and start offset.
    const auto slotCount   = static_cast<size_t>((transferSize + kSlotSize - 1ull) / kSlotSize);
    const auto startsBound = 2u + slotCount + boundaryCount * transferStartOffsets.size();
    std::vector<VkDeviceSize> starts;
    starts.reserve(startsBound);

    // Both ends of the transfer.
    starts.push_back(0ull);
    starts.push_back(maxStart);

    // One pseudorandom range per slot.
    de::Random rnd(params.getSeed());
    for (VkDeviceSize slotStart = 0ull; slotStart < transferSize; slotStart += kSlotSize)
    {
        const auto slotEnd   = std::min(slotStart + kSlotSize, transferSize);
        const auto slotRange = ((slotEnd - slotStart > kChunkSize) ? (slotEnd - slotStart - kChunkSize) : 0ull);
        starts.push_back(slotStart + rnd.getUint64() % (slotRange + 1ull));
    }

    // Ranges straddling power-of-two boundaries.
    for (VkDeviceSize boundary = kSlotSize; boundary < layout.dstBufferSize; boundary *= 2ull)
    {
        for (const auto transferStart : transferStartOffsets)
        {
            if (boundary > transferStart)
                starts.push_back(boundary - transferStart - kChunkSize / 2ull);
        }
    }

    DE_ASSERT(starts.size() <= startsBound);

    for (auto &start : starts)
        start = std::min(start, maxStart) & dwordMask;

    std::sort(begin(starts), end(starts));

    // Chunks may overlap or touch (e.g. a slot's pseudorandom chunk and a boundary one), but they become the regions of
    // a single vkCmdCopyBuffer call, which must not overlap. Merge them: all chunks have the same size and their starts
    // are sorted, so a chunk starting before the end of the current range only extends it.
    std::vector<Range> ranges;
    ranges.reserve(starts.size());
    for (const auto start : starts)
    {
        if (!ranges.empty() && start <= ranges.back().offset + ranges.back().size)
            ranges.back().size = start + kChunkSize - ranges.back().offset;
        else
            ranges.push_back(Range{start, kChunkSize});
    }

    return ranges;
}

// Usable size of each memory heap: half the heap size, leaving room for other users of the heap. The memory budget is
// not used on purpose: it depends on other processes, so support could change from one run to the next.
std::vector<VkDeviceSize> getHeapLimits(const VkPhysicalDeviceMemoryProperties &memProps)
{
    std::vector<VkDeviceSize> limits;
    limits.reserve(memProps.memoryHeapCount);
    for (uint32_t i = 0u; i < memProps.memoryHeapCount; ++i)
        limits.push_back(memProps.memoryHeaps[i].size / 2ull);
    return limits;
}

// A memory type matches a preference if it has all the wanted flags and none of the unwanted ones.
struct MemoryPreference
{
    VkMemoryPropertyFlags wanted;
    VkMemoryPropertyFlags unwanted;
};

// Memory type preferences for a buffer of the given kind and role, from best to worst. The last one only has the
// required flags. Host-visible sources prefer non-cached (write-combined) memory, like upload staging buffers, and
// host-visible destinations prefer cached memory, like readback buffers, so both paths are covered. For both, not being
// device-local is more important than the cached property.
std::vector<MemoryPreference> getMemoryPreferences(MemoryKind kind, bool isSource)
{
    const VkMemoryPropertyFlags local   = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    const VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    const VkMemoryPropertyFlags cached  = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

    if (kind == MemoryKind::DEVICE)
        return {{local, visible}, {local, 0u}};

    if (isSource)
        return {{visible, local | cached}, {visible, local}, {visible, cached}, {visible, 0u}};

    return {{visible | cached, local}, {visible, local}, {visible | cached, 0u}, {visible, 0u}};
}

// Returns the best memory type of the given kind and role whose heap can hold the given size, or throws
// NotSupportedError. Among types matching the same preference, the first one is used.
uint32_t chooseMemoryType(const VkPhysicalDeviceMemoryProperties &memProps, uint32_t allowedTypeBits, MemoryKind kind,
                          bool isSource, VkDeviceSize size, const std::vector<VkDeviceSize> &heapLimits)
{
    VkMemoryPropertyFlags forbidden = (VK_MEMORY_PROPERTY_PROTECTED_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT);
#ifndef CTS_USES_VULKANSC
    forbidden |= (VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD | VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD);
#endif // CTS_USES_VULKANSC

    for (const auto &preference : getMemoryPreferences(kind, isSource))
    {
        for (uint32_t i = 0u; i < memProps.memoryTypeCount; ++i)
        {
            const auto &memType = memProps.memoryTypes[i];
            const auto flags    = memType.propertyFlags;

            if ((allowedTypeBits & (1u << i)) == 0u)
                continue;
            if ((flags & preference.wanted) != preference.wanted)
                continue;
            if ((flags & (preference.unwanted | forbidden)) != 0u)
                continue;
            if (heapLimits.at(memType.heapIndex) < size)
                continue;

            return i;
        }
    }

    TCU_THROW(NotSupportedError, std::string("No suitable memory type for ") + getMemoryKindName(kind) +
                                     " memory with enough heap space for " + std::to_string(size) + " bytes");
}

// Allocates memory for the given buffer, dedicated to it or not.
Move<VkDeviceMemory> allocateLargeMemory(const DeviceInterface &vkd, VkDevice device, VkBuffer buffer,
                                         VkDeviceSize size, uint32_t memoryTypeIndex, bool dedicated,
                                         bool deviceAddress)
{
    VkMemoryDedicatedAllocateInfo dedicatedInfo = initVulkanStructure();
    dedicatedInfo.buffer                        = buffer;

    VkMemoryAllocateFlagsInfo flagsInfo = initVulkanStructure();
    flagsInfo.flags                     = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;

    VkMemoryAllocateInfo allocateInfo = initVulkanStructure();
    allocateInfo.allocationSize       = size;
    allocateInfo.memoryTypeIndex      = memoryTypeIndex;

    const auto addToChain = makeStructChainAdder(&allocateInfo);
    if (dedicated)
        addToChain(&dedicatedInfo);
    if (deviceAddress)
        addToChain(&flagsInfo);

    VkDeviceMemory memory = VK_NULL_HANDLE;
    const auto result     = vkd.allocateMemory(device, &allocateInfo, nullptr, &memory);

    if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY)
    {
        TCU_THROW(NotSupportedError, "Out of memory allocating " + std::to_string(size) + " bytes from memory type " +
                                         std::to_string(memoryTypeIndex));
    }
    VK_CHECK(result);

    return Move<VkDeviceMemory>(check<VkDeviceMemory>(memory), Deleter<VkDeviceMemory>(vkd, device, nullptr));
}

// Memory chosen for a large buffer.
struct MemoryPlan
{
    VkMemoryRequirements memReqs;
    VkDeviceSize memoryOffset; // Bind offset inside the allocation.
    VkDeviceSize allocationSize;
    uint32_t memoryTypeIndex;
};

// Memory chosen for the source (copies only) and the destination buffers.
struct MemoryPlans
{
    MemoryPlan src;
    MemoryPlan dst;
};

// Queue families that use the large buffers: the universal one and, if different, the tested one.
std::vector<uint32_t> getLargeBufferQueueFamilies(Context &context, const Params &params)
{
    const auto universalQfIndex = context.getUniversalQueueFamilyIndex();
    std::vector<uint32_t> queueFamilies{universalQfIndex};

    if (params.queueType == QueueType::TRANSFER)
    {
        const auto transferQfIndex = static_cast<uint32_t>(context.getTransferQueueFamilyIndex());
        if (transferQfIndex != universalQfIndex)
            queueFamilies.push_back(transferQfIndex);
    }

    return queueFamilies;
}

// The create info points to queueFamilies, which must outlive it.
VkBufferCreateInfo makeLargeBufferCreateInfo(const Params &params, const Layout &layout, bool isSource,
                                             const std::vector<uint32_t> &queueFamilies)
{
    VkBufferUsageFlags usage = (VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    if (params.useAddressCommands)
        usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

    const auto size = (isSource ? layout.srcBufferSize : layout.dstBufferSize);

    VkBufferCreateInfo createInfo = makeBufferCreateInfo(size, usage);
    createInfo.sharingMode = ((queueFamilies.size() > 1u) ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE);
    createInfo.queueFamilyIndexCount = de::sizeU32(queueFamilies);
    createInfo.pQueueFamilyIndices   = de::dataOrNull(queueFamilies);
    return createInfo;
}

// Creates a large buffer, throwing NotSupportedError on out-of-memory errors: without maintenance4 there is no
// maxBufferSize to check beforehand.
Move<VkBuffer> createLargeBuffer(const DeviceInterface &vkd, VkDevice device, const VkBufferCreateInfo &createInfo)
{
    VkBuffer buffer   = VK_NULL_HANDLE;
    const auto result = vkd.createBuffer(device, &createInfo, nullptr, &buffer);

    if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY)
        TCU_THROW(NotSupportedError,
                  "Out of memory creating a buffer of " + std::to_string(createInfo.size) + " bytes");
    VK_CHECK(result);

    return Move<VkBuffer>(check<VkBuffer>(buffer), Deleter<VkBuffer>(vkd, device, nullptr));
}

// Chooses the memory for the large buffers, throwing NotSupportedError if it cannot be allocated. srcBuffer is ignored
// for fills. Buffers created with identical parameters have identical memory requirements, so checkSupport() can run
// this with temporary buffers and get the same results as the test.
MemoryPlans planLargeBufferMemory(Context &context, const Params &params, VkBuffer srcBuffer, VkBuffer dstBuffer)
{
    const auto ctx               = context.getContextCommonData();
    const auto memProps          = getPhysicalDeviceMemoryProperties(ctx.vki, ctx.physicalDevice);
    const auto heapLimits        = getHeapLimits(memProps);
    const auto maxAllocationSize = context.getMaintenance3Properties().maxMemoryAllocationSize;

    const auto planBuffer = [&](VkBuffer buffer, bool isSource)
    {
        MemoryPlan plan;
        plan.memReqs = getBufferMemoryRequirements(ctx.vkd, ctx.device, buffer);
        plan.memoryOffset =
            ((params.variant == Variant::SUBALLOCATED) ? de::roundUp(kSuballocationOffset, plan.memReqs.alignment) :
                                                         0ull);
        plan.allocationSize = plan.memoryOffset + plan.memReqs.size;

        if (plan.allocationSize > maxAllocationSize)
            TCU_THROW(NotSupportedError, "maxMemoryAllocationSize is smaller than the required allocation size");

        const auto kind = (isSource ? params.srcKind : params.dstKind);
        plan.memoryTypeIndex =
            chooseMemoryType(memProps, plan.memReqs.memoryTypeBits, kind, isSource, plan.allocationSize, heapLimits);
        return plan;
    };

    MemoryPlans plans{};
    plans.dst = planBuffer(dstBuffer, false);

    if (params.isCopy())
    {
        plans.src = planBuffer(srcBuffer, true);

        // Both buffers may come from the same heap.
        const auto srcHeap = memProps.memoryTypes[plans.src.memoryTypeIndex].heapIndex;
        const auto dstHeap = memProps.memoryTypes[plans.dst.memoryTypeIndex].heapIndex;

        if (srcHeap == dstHeap && plans.src.allocationSize + plans.dst.allocationSize > heapLimits.at(srcHeap))
            TCU_THROW(NotSupportedError, "Memory heap " + std::to_string(srcHeap) + " cannot hold both buffers");
    }

    return plans;
}

// A region copied between a staging buffer and a large buffer.
struct StagingRegion
{
    VkDeviceSize stagingOffset;
    VkDeviceSize bufferOffset;
    VkDeviceSize size;
};

// Makes the copy regions for the given staging regions. toStaging selects the direction: from the large buffer to the
// staging buffer (readback) if true, from the staging buffer to the large buffer (setup) if false.
std::vector<VkBufferCopy> makeCopies(const std::vector<StagingRegion> &regions, bool toStaging)
{
    std::vector<VkBufferCopy> copies;
    copies.reserve(regions.size());
    for (const auto &region : regions)
    {
        copies.push_back(toStaging ? makeBufferCopy(region.bufferOffset, region.stagingOffset, region.size) :
                                     makeBufferCopy(region.stagingOffset, region.bufferOffset, region.size));
    }
    return copies;
}

VkDeviceSize getTotalSize(const std::vector<StagingRegion> &regions)
{
    return (regions.empty() ? 0ull : regions.back().stagingOffset + regions.back().size);
}

void checkSupport(Context &context, ParamsPtr params)
{
    if (params->queueType == QueueType::TRANSFER)
        context.getTransferQueue(); // Throws NotSupportedError if there is no transfer-only queue.

    const auto layout = getLayout(context, *params);

    // Only the 2 GiB buffers may be over the limits: the 1 GiB ones adapt to them.
    if (std::max(layout.srcBufferSize, layout.dstBufferSize) > getBufferSizeLimit(context, *params))
        TCU_THROW(NotSupportedError, "maxMemoryAllocationSize or maxBufferSize is smaller than the buffer size");

#ifndef CTS_USES_VULKANSC
    if (params->useAddressCommands)
    {
        context.requireDeviceFunctionality("VK_KHR_device_address_commands");

        // VK_KHR_device_address_commands can be supported on Vulkan 1.2 without bufferDeviceAddress.
        if (!context.getBufferDeviceAddressFeatures().bufferDeviceAddress)
            TCU_THROW(NotSupportedError, "bufferDeviceAddress not supported");
    }
#endif // CTS_USES_VULKANSC

    // Check the large buffers can be allocated, using temporary buffers without memory.
    const auto ctx           = context.getContextCommonData();
    const auto queueFamilies = getLargeBufferQueueFamilies(context, *params);
    const auto dstInfo       = makeLargeBufferCreateInfo(*params, layout, false, queueFamilies);
    const auto dstBuffer     = createLargeBuffer(ctx.vkd, ctx.device, dstInfo);
    Move<VkBuffer> srcBuffer;

    if (params->isCopy())
    {
        const auto srcInfo = makeLargeBufferCreateInfo(*params, layout, true, queueFamilies);
        srcBuffer          = createLargeBuffer(ctx.vkd, ctx.device, srcInfo);
    }

    planLargeBufferMemory(context, *params, srcBuffer.get(), *dstBuffer);
}

// Large buffer with its own allocation.
struct LargeBuffer
{
    Move<VkBuffer> buffer;
    Move<VkDeviceMemory> memory;
    MemoryPlan plan;
};

tcu::TestStatus testLargeBufferTransfer(Context &context, ParamsPtr params)
{
    const auto ctx          = context.getContextCommonData();
    auto &log               = context.getTestContext().getLog();
    const auto isCopy       = params->isCopy();
    const auto layout       = getLayout(context, *params);
    const auto transferSize = layout.transferSize;
    const auto srcOffset    = layout.srcOffset;
    const auto dstOffset    = layout.dstOffset;
    const auto seed         = params->getSeed();
    const auto memProps     = getPhysicalDeviceMemoryProperties(ctx.vki, ctx.physicalDevice);

    const auto isTransferQueue = (params->queueType == QueueType::TRANSFER);
    const auto testQueue       = (isTransferQueue ? context.getTransferQueue() : ctx.queue);
    const auto testQfIndex =
        (isTransferQueue ? static_cast<uint32_t>(context.getTransferQueueFamilyIndex()) : ctx.qfIndex);

    // Large buffers.
    const auto queueFamilies = getLargeBufferQueueFamilies(context, *params);

    LargeBuffer srcBuffer;
    LargeBuffer dstBuffer;
    {
        const auto dstInfo = makeLargeBufferCreateInfo(*params, layout, false, queueFamilies);
        dstBuffer.buffer   = createLargeBuffer(ctx.vkd, ctx.device, dstInfo);
    }
    if (isCopy)
    {
        const auto srcInfo = makeLargeBufferCreateInfo(*params, layout, true, queueFamilies);
        srcBuffer.buffer   = createLargeBuffer(ctx.vkd, ctx.device, srcInfo);
    }

    const auto plans = planLargeBufferMemory(context, *params, srcBuffer.buffer.get(), *dstBuffer.buffer);
    srcBuffer.plan   = plans.src;
    dstBuffer.plan   = plans.dst;

    const auto logBuffer = [&](const char *name, const LargeBuffer &largeBuffer)
    {
        const auto &plan    = largeBuffer.plan;
        const auto &memType = memProps.memoryTypes[plan.memoryTypeIndex];
        log << tcu::TestLog::Message << name << " buffer: " << plan.memReqs.size << " bytes, memory type "
            << plan.memoryTypeIndex << " (" << getMemoryPropertyFlagsStr(memType.propertyFlags) << "), heap "
            << memType.heapIndex << " (" << memProps.memoryHeaps[memType.heapIndex].size << " bytes), "
            << (params->isDedicated() ? "dedicated" : "non-dedicated") << " allocation of " << plan.allocationSize
            << " bytes, bound at offset " << plan.memoryOffset << tcu::TestLog::EndMessage;
    };

    for (auto *largeBuffer : {&srcBuffer, &dstBuffer})
    {
        if (!largeBuffer->buffer)
            continue;

        const auto &plan = largeBuffer->plan;
        largeBuffer->memory =
            allocateLargeMemory(ctx.vkd, ctx.device, *largeBuffer->buffer, plan.allocationSize, plan.memoryTypeIndex,
                                params->isDedicated(), params->useAddressCommands);
        VK_CHECK(ctx.vkd.bindBufferMemory(ctx.device, *largeBuffer->buffer, *largeBuffer->memory, plan.memoryOffset));
    }

    if (isCopy)
        logBuffer("Source", srcBuffer);
    logBuffer("Destination", dstBuffer);

    // Staging regions: destination margins first, then the sampled ranges.
    const auto sampledRanges = getSampledRanges(*params, layout);

    std::vector<StagingRegion> srcRegions;
    std::vector<StagingRegion> dstRegions;
    std::vector<Range> margins;
    if (dstOffset > 0ull)
        margins.push_back(Range{0ull, dstOffset});
    margins.push_back(Range{dstOffset + transferSize, kMargin});
    {
        VkDeviceSize srcStagingOffset = 0ull;
        VkDeviceSize dstStagingOffset = 0ull;

        for (const auto &margin : margins)
        {
            dstRegions.push_back(StagingRegion{dstStagingOffset, margin.offset, margin.size});
            dstStagingOffset += margin.size;
        }

        for (const auto &range : sampledRanges)
        {
            srcRegions.push_back(StagingRegion{srcStagingOffset, srcOffset + range.offset, range.size});
            dstRegions.push_back(StagingRegion{dstStagingOffset, dstOffset + range.offset, range.size});
            srcStagingOffset += range.size;
            dstStagingOffset += range.size;
        }
    }

    log << tcu::TestLog::Message << "Transfer size: " << transferSize << " bytes, source offset " << srcOffset
        << ", destination offset " << dstOffset << "; checking " << sampledRanges.size() << " sampled ranges and "
        << margins.size() << " untouched margins" << tcu::TestLog::EndMessage;

    // Expected destination contents, in staging order.
    std::vector<uint32_t> expected(static_cast<size_t>(getTotalSize(dstRegions) / kDwordSize), kSentinel);
    std::vector<uint32_t> srcData;
    {
        if (isCopy)
            srcData.reserve(static_cast<size_t>(getTotalSize(srcRegions) / kDwordSize));

        for (size_t i = margins.size(); i < dstRegions.size(); ++i) // Skip the margins.
        {
            const auto &dstRegion = dstRegions.at(i);
            const auto srcRegion  = (isCopy ? srcRegions.at(i - margins.size()) : StagingRegion{});

            for (VkDeviceSize offset = 0ull; offset < dstRegion.size; offset += kDwordSize)
            {
                const auto value = (isCopy ? getPatternValue(seed, srcRegion.bufferOffset + offset) : kFillValue);
                expected.at(static_cast<size_t>((dstRegion.stagingOffset + offset) / kDwordSize)) = value;
                if (isCopy)
                    srcData.push_back(value);
            }
        }
    }

    // Staging buffers, only used on the universal queue.
    const auto stagingUsage = (VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    std::unique_ptr<BufferWithMemory> srcStaging;
    if (isCopy)
    {
        const auto srcStagingInfo = makeBufferCreateInfo(de::dataSize(srcData), stagingUsage);
        srcStaging =
            std::make_unique<BufferWithMemory>(ctx.vkd, ctx.device, ctx.allocator, srcStagingInfo, HostIntent::W);
        srcStaging->writeData(de::dataOrNull(srcData), de::dataSize(srcData));
    }

    const auto dstStagingInfo = makeBufferCreateInfo(de::dataSize(expected), stagingUsage);
    BufferWithMemory dstStaging(ctx.vkd, ctx.device, ctx.allocator, dstStagingInfo, HostIntent::RW);
    {
        const std::vector<uint32_t> sentinels(expected.size(), kSentinel);
        dstStaging.writeData(de::dataOrNull(sentinels), de::dataSize(sentinels));
    }

    // Each submission below is waited on before the next one: the fence signal makes the device writes available,
    // and the implicit host-to-device dependency of the next submission makes them visible to it.
    const CommandPoolWithBuffer universalCmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const CommandPoolWithBuffer testCmd(ctx.vkd, ctx.device, testQfIndex);

    // Setup.
    {
        const auto cmdBuffer = *universalCmd.cmdBuffer;
        beginCommandBuffer(ctx.vkd, cmdBuffer);
        if (isCopy)
        {
            const auto copies = makeCopies(srcRegions, false);
            ctx.vkd.cmdCopyBuffer(cmdBuffer, **srcStaging, *srcBuffer.buffer, de::sizeU32(copies),
                                  de::dataOrNull(copies));
        }
        {
            const auto copies = makeCopies(dstRegions, false);
            ctx.vkd.cmdCopyBuffer(cmdBuffer, *dstStaging, *dstBuffer.buffer, de::sizeU32(copies),
                                  de::dataOrNull(copies));
        }
        endCommandBuffer(ctx.vkd, cmdBuffer);
        submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);
    }

    // Tested command.
    {
        const auto cmdBuffer = *testCmd.cmdBuffer;
        beginCommandBuffer(ctx.vkd, cmdBuffer);
#ifndef CTS_USES_VULKANSC
        if (params->useAddressCommands)
        {
            const VkAddressCommandFlagsKHR addressFlags = VK_ADDRESS_COMMAND_FULLY_BOUND_BIT_KHR;
            const auto dstAddress = getBufferDeviceAddress(ctx.vkd, ctx.device, *dstBuffer.buffer);
            const VkDeviceAddressRangeKHR dstRange{dstAddress + dstOffset, transferSize};

            if (isCopy)
            {
                const auto srcAddress = getBufferDeviceAddress(ctx.vkd, ctx.device, *srcBuffer.buffer);
                const VkDeviceAddressRangeKHR srcRange{srcAddress + srcOffset, transferSize};

                VkDeviceMemoryCopyKHR region = initVulkanStructure();
                region.srcRange              = srcRange;
                region.srcFlags              = addressFlags;
                region.dstRange              = dstRange;
                region.dstFlags              = addressFlags;

                VkCopyDeviceMemoryInfoKHR copyInfo = initVulkanStructure();
                copyInfo.regionCount               = 1u;
                copyInfo.pRegions                  = &region;

                ctx.vkd.cmdCopyMemoryKHR(cmdBuffer, &copyInfo);
            }
            else
                ctx.vkd.cmdFillMemoryKHR(cmdBuffer, &dstRange, addressFlags, kFillValue);
        }
        else
#endif // CTS_USES_VULKANSC
        {
            if (isCopy)
            {
                const auto copy = makeBufferCopy(srcOffset, dstOffset, transferSize);
                ctx.vkd.cmdCopyBuffer(cmdBuffer, *srcBuffer.buffer, *dstBuffer.buffer, 1u, &copy);
            }
            else
                ctx.vkd.cmdFillBuffer(cmdBuffer, *dstBuffer.buffer, dstOffset, transferSize, kFillValue);
        }
        endCommandBuffer(ctx.vkd, cmdBuffer);
        submitCommandsAndWait(ctx.vkd, ctx.device, testQueue, cmdBuffer);
    }

    // Readback.
    {
        const auto cmdBuffer = *universalCmd.cmdBuffer;
        const auto copies    = makeCopies(dstRegions, true);
        const auto barrier   = makeMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);

        ctx.vkd.resetCommandBuffer(cmdBuffer, 0u);
        beginCommandBuffer(ctx.vkd, cmdBuffer);
        ctx.vkd.cmdCopyBuffer(cmdBuffer, *dstBuffer.buffer, *dstStaging, de::sizeU32(copies), de::dataOrNull(copies));
        cmdPipelineMemoryBarrier(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                                 &barrier);
        endCommandBuffer(ctx.vkd, cmdBuffer);
        submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);
    }

    std::vector<uint32_t> result(expected.size());
    dstStaging.readData(de::dataOrNull(result), de::dataSize(result));

    if (std::memcmp(de::dataOrNull(result), de::dataOrNull(expected), de::dataSize(expected)) != 0)
    {
        size_t errorCount = 0u;

        for (const auto &region : dstRegions)
        {
            for (VkDeviceSize offset = 0ull; offset < region.size; offset += kDwordSize)
            {
                const auto idx = static_cast<size_t>((region.stagingOffset + offset) / kDwordSize);
                if (result.at(idx) == expected.at(idx))
                    continue;

                if (errorCount < kMaxLoggedErrors)
                {
                    log << tcu::TestLog::Message << "Unexpected value at destination offset "
                        << region.bufferOffset + offset << ": expected " << tcu::toHex(expected.at(idx))
                        << " but found " << tcu::toHex(result.at(idx)) << tcu::TestLog::EndMessage;
                }
                ++errorCount;
            }
        }

        log << tcu::TestLog::Message << errorCount << " unexpected values found in the checked ranges"
            << tcu::TestLog::EndMessage;
        TCU_FAIL("Unexpected values in the destination buffer; check log for details --");
    }

    return tcu::TestStatus::pass("Pass");
}

} // namespace

void addLargeBufferTransferCases(tcu::TestCaseGroup *group, Operation operation, QueueType queueType,
                                 bool useAddressCommands)
{
    // Each case allocates gigabytes of memory, so do not run them in parallel processes.
    group->setUseFraction0(true);

    const std::vector<MemoryKind> kinds{MemoryKind::HOST, MemoryKind::DEVICE};

    for (const uint32_t sizeGiB : {1u, 2u})
    {
        const auto sizePrefix = std::to_string(sizeGiB) + "gib_";

        // The extra variants only use 1 GiB and classic commands, to limit the run time.
        std::vector<Variant> variants{Variant::BASE};
        if (sizeGiB == 1u && !useAddressCommands)
        {
            variants.push_back(Variant::OFFSET);
            variants.push_back(Variant::NON_DEDICATED);
            variants.push_back(Variant::SUBALLOCATED);
        }

        for (const auto variant : variants)
        {
            if (operation == Operation::COPY)
            {
                for (const auto srcKind : kinds)
                {
                    for (const auto dstKind : kinds)
                    {
                        const auto name = sizePrefix + getMemoryKindName(srcKind) + "_to_" +
                                          getMemoryKindName(dstKind) + getVariantSuffix(variant);
                        const auto params = std::make_shared<const Params>(
                            Params{operation, queueType, sizeGiB, srcKind, dstKind, useAddressCommands, variant});
                        addFunctionCase(group, name, checkSupport, testLargeBufferTransfer, params);
                    }
                }
            }
            else
            {
                for (const auto dstKind : kinds)
                {
                    const auto name = "fill_" + sizePrefix + getMemoryKindName(dstKind) +
                                      (useAddressCommands ? "_device_address" : "") + getVariantSuffix(variant);
                    const auto params = std::make_shared<const Params>(
                        Params{operation, queueType, sizeGiB, dstKind, dstKind, useAddressCommands, variant});
                    addFunctionCase(group, name, checkSupport, testLargeBufferTransfer, params);
                }
            }
        }
    }
}

} // namespace LargeBufferTransfer
} // namespace vkt
