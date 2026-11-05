/*-------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2016 Google Inc.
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
 * \brief Platform Synchronization tests
 *//*--------------------------------------------------------------------*/

#include "vktSynchronizationSmokeTests.hpp"
#include "vktSynchronizationUtil.hpp"

#include "vktTestCaseUtil.hpp"
#include "vktCustomInstancesDevices.hpp"

#include "vkPlatform.hpp"
#include "vkStrUtil.hpp"
#include "vkRef.hpp"
#include "vkRefUtil.hpp"
#include "vkDeviceUtil.hpp"
#include "vkSafetyCriticalUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkBarrierUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkImageUtil.hpp"

#include "tcuTestLog.hpp"
#include "tcuFormatUtil.hpp"
#include "tcuCommandLine.hpp"
#include "tcuTextureUtil.hpp"
#include "tcuImageCompare.hpp"

#include "deUniquePtr.hpp"
#include "vkMemUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkPrograms.hpp"
#include "vkTypeUtil.hpp"
#include "vkCmdUtil.hpp"

#include <limits>
#include <vector>
#include <sstream>
#include <cstring>

namespace vkt::synchronization
{

using namespace vk;
using namespace tcu;

namespace
{

using de::MovePtr;
using std::string;
using std::vector;
using tcu::TestLog;

static const uint64_t DEFAULT_TIMEOUT = 2ull * 1000 * 1000 * 1000; //!< 2 seconds in nanoseconds

struct SemaphoreTestConfig
{
    SynchronizationType synchronizationType;
    VkSemaphoreType semaphoreType;
};

void initShaders(SourceCollections &shaderCollection, SemaphoreTestConfig)
{
    shaderCollection.glslSources.add("glslvert") << glu::VertexSource("#version 310 es\n"
                                                                      "precision mediump float;\n"
                                                                      "layout (location = 0) in vec4 vertexPosition;\n"
                                                                      "void main()\n"
                                                                      "{\n"
                                                                      "    gl_Position = vertexPosition;\n"
                                                                      "}\n");

    shaderCollection.glslSources.add("glslfrag") << glu::FragmentSource("#version 310 es\n"
                                                                        "precision mediump float;\n"
                                                                        "layout (location = 0) out vec4 outputColor;\n"
                                                                        "void main()\n"
                                                                        "{\n"
                                                                        "    outputColor = vec4(1.0, 0.0, 0.0, 1.0);\n"
                                                                        "}\n");
}

void buildShaders(SourceCollections &shaderCollection)
{
    initShaders(shaderCollection, {SynchronizationType::LEGACY, VK_SEMAPHORE_TYPE_BINARY});
}

// Smoke test that needs no graphics queue; everything else in this group synchronizes a draw.
struct NonGraphicsSmokeConfig
{
    SynchronizationType type;
    bool transferWork; //!< produce the data with a copy instead of a dispatch
};

constexpr uint32_t NON_GRAPHICS_SMOKE_VALUE_COUNT = 256u;
constexpr uint32_t NON_GRAPHICS_SMOKE_LOCAL_SIZE  = 64u;

void initNonGraphicsSmokeShaders(SourceCollections &shaderCollection, NonGraphicsSmokeConfig config)
{
    if (config.transferWork)
        return;

    std::ostringstream comp;
    comp << "#version 450\n"
         << "layout(local_size_x = " << NON_GRAPHICS_SMOKE_LOCAL_SIZE << ") in;\n"
         << "layout(set = 0, binding = 0, std430) writeonly buffer Out { uint v[]; } outBuffer;\n"
         << "void main (void)\n"
         << "{\n"
         << "    outBuffer.v[gl_GlobalInvocationID.x] = gl_GlobalInvocationID.x + 1u;\n"
         << "}\n";
    shaderCollection.glslSources.add("smokecomp") << glu::ComputeSource(comp.str());
}

void checkNonGraphicsSmokeSupport(Context &context, NonGraphicsSmokeConfig config)
{
    if (config.type == SynchronizationType::SYNCHRONIZATION2)
        context.requireDeviceFunctionality("VK_KHR_synchronization2");
}

// Two submissions chained with a binary semaphore and waited on with a fence.
tcu::TestStatus testNonGraphicsSmoke(Context &context, const QueueData &queueData, NonGraphicsSmokeConfig config)
{
    const DeviceInterface &vk     = context.getDeviceInterface();
    const VkDevice device         = context.getDevice();
    Allocator &allocator          = context.getDefaultAllocator();
    const VkDeviceSize bufferSize = NON_GRAPHICS_SMOKE_VALUE_COUNT * sizeof(uint32_t);

    // both flavours leave the same values behind, so they share the verification below
    std::vector<uint32_t> expected(NON_GRAPHICS_SMOKE_VALUE_COUNT);
    for (uint32_t ndx = 0; ndx < NON_GRAPHICS_SMOKE_VALUE_COUNT; ++ndx)
        expected[ndx] = ndx + 1u;

    BufferWithMemory workBuffer(vk, device, allocator,
                                makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                     VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT),
                                MemoryRequirement::Any);
    BufferWithMemory resultBuffer(vk, device, allocator,
                                  makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT),
                                  MemoryRequirement::HostVisible);

    // only built for the compute flavour, but has to outlive the command buffer either way
    Move<VkDescriptorSetLayout> setLayout;
    Move<VkDescriptorPool> descriptorPool;
    Move<VkDescriptorSet> descriptorSet;
    Move<VkPipelineLayout> pipelineLayout;
    Move<VkShaderModule> shaderModule;
    Move<VkPipeline> pipeline;

    if (!config.transferWork)
    {
        setLayout = DescriptorSetLayoutBuilder()
                        .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
                        .build(vk, device);
        descriptorPool = DescriptorPoolBuilder()
                             .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
                             .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
        descriptorSet                                  = makeDescriptorSet(vk, device, *descriptorPool, *setLayout);
        const VkDescriptorBufferInfo bufferDescription = makeDescriptorBufferInfo(*workBuffer, 0ull, bufferSize);
        DescriptorSetUpdateBuilder()
            .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufferDescription)
            .update(vk, device);

        pipelineLayout = makePipelineLayout(vk, device, *setLayout);
        shaderModule   = createShaderModule(vk, device, context.getBinaryCollection().get("smokecomp"), 0u);
        pipeline       = makeComputePipeline(vk, device, *pipelineLayout, *shaderModule);
    }

    const Move<VkCommandPool> cmdPool =
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueData.familyIndex);
    const Move<VkCommandBuffer> workCmdBuffer   = makeCommandBuffer(vk, device, *cmdPool);
    const Move<VkCommandBuffer> resultCmdBuffer = makeCommandBuffer(vk, device, *cmdPool);
    const Move<VkSemaphore> semaphore           = createSemaphore(vk, device);
    const Move<VkFence> fence                   = createFence(vk, device);

    beginCommandBuffer(vk, *workCmdBuffer);
    if (config.transferWork)
        vk.cmdUpdateBuffer(*workCmdBuffer, *workBuffer, 0ull, bufferSize, expected.data());
    else
    {
        vk.cmdBindPipeline(*workCmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
        vk.cmdBindDescriptorSets(*workCmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipelineLayout, 0u, 1u,
                                 &descriptorSet.get(), 0u, nullptr);
        vk.cmdDispatch(*workCmdBuffer, NON_GRAPHICS_SMOKE_VALUE_COUNT / NON_GRAPHICS_SMOKE_LOCAL_SIZE, 1u, 1u);
    }
    endCommandBuffer(vk, *workCmdBuffer);

    const VkPipelineStageFlags2KHR workStageMask =
        (config.transferWork ? VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR : VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR);
    const VkAccessFlags2KHR workAccessMask =
        (config.transferWork ? VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR : VK_ACCESS_2_SHADER_WRITE_BIT_KHR);

    beginCommandBuffer(vk, *resultCmdBuffer);
    {
        SynchronizationWrapperPtr barrierWrapper = getSynchronizationWrapper(config.type, vk, false);
        const VkBufferMemoryBarrier2KHR bufferBarrier =
            makeBufferMemoryBarrier2(workStageMask, workAccessMask, VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR,
                                     VK_ACCESS_2_TRANSFER_READ_BIT_KHR, *workBuffer, 0ull, bufferSize);
        VkDependencyInfoKHR dependencyInfo = makeCommonDependencyInfo(nullptr, &bufferBarrier);
        barrierWrapper->cmdPipelineBarrier(*resultCmdBuffer, &dependencyInfo);

        const VkBufferCopy copyRegion = {0ull, 0ull, bufferSize};
        vk.cmdCopyBuffer(*resultCmdBuffer, *workBuffer, *resultBuffer, 1u, &copyRegion);
    }
    endCommandBuffer(vk, *resultCmdBuffer);

    // first submission produces the data and signals the semaphore, second one waits on it and copies the result out
    {
        SynchronizationWrapperPtr submitWrapper                = getSynchronizationWrapper(config.type, vk, false, 2u);
        const VkCommandBufferSubmitInfoKHR workCmdBufferInfo   = makeCommonCommandBufferSubmitInfo(*workCmdBuffer);
        const VkCommandBufferSubmitInfoKHR resultCmdBufferInfo = makeCommonCommandBufferSubmitInfo(*resultCmdBuffer);
        const VkSemaphoreSubmitInfoKHR signalInfo = makeCommonSemaphoreSubmitInfo(*semaphore, 0u, workStageMask);
        const VkSemaphoreSubmitInfoKHR waitInfo =
            makeCommonSemaphoreSubmitInfo(*semaphore, 0u, VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR);

        submitWrapper->addSubmitInfo(0u, nullptr, 1u, &workCmdBufferInfo, 1u, &signalInfo);
        submitWrapper->addSubmitInfo(1u, &waitInfo, 1u, &resultCmdBufferInfo, 0u, nullptr);
        VK_CHECK(submitWrapper->queueSubmit(queueData.handle, *fence));
    }

    if (VK_SUCCESS != vk.waitForFences(device, 1u, &fence.get(), true, std::numeric_limits<uint64_t>::max()))
        return tcu::TestStatus::fail("Failed to wait for the fence");

    invalidateAlloc(vk, device, resultBuffer.getAllocation());

    const uint32_t *result = static_cast<const uint32_t *>(resultBuffer.getAllocation().getHostPtr());
    for (uint32_t ndx = 0; ndx < NON_GRAPHICS_SMOKE_VALUE_COUNT; ++ndx)
        if (result[ndx] != expected[ndx])
        {
            context.getTestContext().getLog() << TestLog::Message << "Unexpected value at index " << ndx << ", got "
                                              << result[ndx] << ", expected " << expected[ndx] << TestLog::EndMessage;
            return tcu::TestStatus::fail("Unexpected value in the result buffer");
        }

    return tcu::TestStatus::pass("Pass");
}

void addNonGraphicsSmokeTests(tcu::TestCaseGroup *group, SynchronizationType type)
{
    // dispatches run on compute capable families, copies on the transfer family as well
    addFunctionCaseWithProgramsMultiQueue(group, "compute", COMPUTE_QUEUE, checkNonGraphicsSmokeSupport,
                                          initNonGraphicsSmokeShaders, testNonGraphicsSmoke,
                                          NonGraphicsSmokeConfig{type, false});
    addFunctionCaseWithProgramsMultiQueue(group, "transfer", TRANSFER_QUEUE, checkNonGraphicsSmokeSupport,
                                          initNonGraphicsSmokeShaders, testNonGraphicsSmoke,
                                          NonGraphicsSmokeConfig{type, true});
}

static CustomDevice createTestDevice(Context &context, SemaphoreTestConfig &config, const InstanceWrapper &instance,
                                     uint32_t *outQueueFamilyIndex)
{
    const InstanceInterface &vki    = instance.getDriver();
    VkPhysicalDevice physicalDevice = instance.getPhysicalDevice();
    VkDeviceQueueCreateInfo queueInfo;
    VkDeviceCreateInfo deviceInfo;
    size_t queueNdx;
    const uint32_t queueCount             = 2u;
    const float queuePriority[queueCount] = {1.0f, 1.0f};

    const vector<VkQueueFamilyProperties> queueProps      = getPhysicalDeviceQueueFamilyProperties(vki, physicalDevice);
    const VkPhysicalDeviceFeatures physicalDeviceFeatures = getPhysicalDeviceFeatures(vki, physicalDevice);
    VkPhysicalDeviceFeatures2 physicalDeviceFeatures2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, nullptr,
                                                      physicalDeviceFeatures};
    VkPhysicalDeviceSynchronization2FeaturesKHR synchronization2Features{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR, nullptr, true};
    VkPhysicalDeviceTimelineSemaphoreFeatures timelineSemaphoreFeatures{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES, nullptr, true};
    void **nextPtr = &physicalDeviceFeatures2.pNext;

    for (queueNdx = 0; queueNdx < queueProps.size(); queueNdx++)
    {
        if ((queueProps[queueNdx].queueFlags & VK_QUEUE_GRAPHICS_BIT) == VK_QUEUE_GRAPHICS_BIT &&
            (queueProps[queueNdx].queueCount >= queueCount))
            break;
    }

    if (queueNdx >= queueProps.size())
    {
        // No queue family index found
        std::ostringstream msg;
        msg << "Cannot create device with " << queueCount << " graphics queues";

        throw tcu::NotSupportedError(msg.str());
    }

    std::memset(&queueInfo, 0, sizeof(queueInfo));
    std::memset(&deviceInfo, 0, sizeof(deviceInfo));

    std::memset(&queueInfo, 0xcd, sizeof(queueInfo));
    queueInfo.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.pNext            = nullptr;
    queueInfo.flags            = (VkDeviceQueueCreateFlags)0u;
    queueInfo.queueFamilyIndex = (uint32_t)queueNdx;
    queueInfo.queueCount       = queueCount;
    queueInfo.pQueuePriorities = queuePriority;

    vector<const char *> deviceExtensions;
    bool useFeatures2 = false;
    if (config.semaphoreType == VK_SEMAPHORE_TYPE_TIMELINE)
    {
        if (!isCoreDeviceExtension(context.getUsedApiVersion(), "VK_KHR_timeline_semaphore"))
            deviceExtensions.push_back("VK_KHR_timeline_semaphore");
        addToChainVulkanStructure(&nextPtr, timelineSemaphoreFeatures);
        useFeatures2 = true;
    }
    if (config.synchronizationType == SynchronizationType::SYNCHRONIZATION2)
    {
        deviceExtensions.push_back("VK_KHR_synchronization2");
        addToChainVulkanStructure(&nextPtr, synchronization2Features);
        useFeatures2 = true;
    }

    void *pNext = !useFeatures2 ? nullptr : &physicalDeviceFeatures2;

    std::memset(&deviceInfo, 0xcd, sizeof(deviceInfo));
    deviceInfo.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    deviceInfo.pNext                   = pNext;
    deviceInfo.flags                   = (VkDeviceCreateFlags)0u;
    deviceInfo.queueCreateInfoCount    = 1u;
    deviceInfo.pQueueCreateInfos       = &queueInfo;
    deviceInfo.enabledExtensionCount   = static_cast<uint32_t>(deviceExtensions.size());
    deviceInfo.ppEnabledExtensionNames = deviceExtensions.empty() ? nullptr : &deviceExtensions[0];
    deviceInfo.enabledLayerCount       = 0u;
    deviceInfo.ppEnabledLayerNames     = nullptr;
    deviceInfo.pEnabledFeatures        = !useFeatures2 ? &physicalDeviceFeatures : nullptr;

    *outQueueFamilyIndex = queueInfo.queueFamilyIndex;

    return instance.createCustomDevice(physicalDevice, &deviceInfo);
}

struct BufferParameters
{
    const void *memory;
    VkDeviceSize size;
    VkBufferUsageFlags usage;
    VkSharingMode sharingMode;
    uint32_t queueFamilyCount;
    const uint32_t *queueFamilyIndex;
    VkAccessFlags inputBarrierFlags;
};

struct Buffer
{
    MovePtr<Allocation> allocation;
    vector<VkMemoryBarrier> memoryBarrier;
    vk::Move<VkBuffer> buffer;
};

void createVulkanBuffer(const DeviceInterface &vkd, VkDevice device, Allocator &allocator,
                        const BufferParameters &bufferParameters, Buffer &buffer, MemoryRequirement visibility)
{
    VkBufferCreateInfo bufferCreateParams;

    std::memset(&bufferCreateParams, 0xcd, sizeof(bufferCreateParams));
    bufferCreateParams.sType                 = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferCreateParams.pNext                 = nullptr;
    bufferCreateParams.flags                 = 0;
    bufferCreateParams.size                  = bufferParameters.size;
    bufferCreateParams.usage                 = bufferParameters.usage;
    bufferCreateParams.sharingMode           = bufferParameters.sharingMode;
    bufferCreateParams.queueFamilyIndexCount = bufferParameters.queueFamilyCount;
    bufferCreateParams.pQueueFamilyIndices   = bufferParameters.queueFamilyIndex;

    buffer.buffer     = createBuffer(vkd, device, &bufferCreateParams);
    buffer.allocation = allocator.allocate(getBufferMemoryRequirements(vkd, device, *buffer.buffer), visibility);

    VK_CHECK(
        vkd.bindBufferMemory(device, *buffer.buffer, buffer.allocation->getMemory(), buffer.allocation->getOffset()));

    // If caller provides a host memory buffer for the allocation, then go
    // ahead and copy the provided data into the allocation and update the
    // barrier list with the associated access
    if (bufferParameters.memory != nullptr)
    {
        VkMemoryBarrier barrier;

        std::memcpy(buffer.allocation->getHostPtr(), bufferParameters.memory, (size_t)bufferParameters.size);
        flushAlloc(vkd, device, *buffer.allocation);

        std::memset(&barrier, 0xcd, sizeof(barrier));
        barrier.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        barrier.pNext         = nullptr;
        barrier.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
        barrier.dstAccessMask = bufferParameters.inputBarrierFlags;

        buffer.memoryBarrier.push_back(barrier);
    }
}

struct ImageParameters
{
    VkImageType imageType;
    VkFormat format;
    VkExtent3D extent3D;
    uint32_t mipLevels;
    VkSampleCountFlagBits samples;
    VkImageTiling tiling;
    VkBufferUsageFlags usage;
    VkSharingMode sharingMode;
    uint32_t queueFamilyCount;
    const uint32_t *queueFamilyNdxList;
    VkImageLayout initialLayout;
    VkImageLayout finalLayout;
    VkAccessFlags barrierInputMask;
};

struct Image
{
    vk::Move<VkImage> image;
    vk::Move<VkImageView> imageView;
    MovePtr<Allocation> allocation;
    vector<VkImageMemoryBarrier> imageMemoryBarrier;
};

void createVulkanImage(const DeviceInterface &vkd, VkDevice device, Allocator &allocator,
                       const ImageParameters &imageParameters, Image &image, MemoryRequirement visibility)
{
    VkComponentMapping componentMap;
    VkImageSubresourceRange subresourceRange;
    VkImageViewCreateInfo imageViewCreateInfo;
    VkImageCreateInfo imageCreateParams;
    VkImageMemoryBarrier imageBarrier;

    std::memset(&imageCreateParams, 0xcd, sizeof(imageCreateParams));
    imageCreateParams.sType                 = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageCreateParams.pNext                 = nullptr;
    imageCreateParams.flags                 = 0;
    imageCreateParams.imageType             = imageParameters.imageType;
    imageCreateParams.format                = imageParameters.format;
    imageCreateParams.extent                = imageParameters.extent3D;
    imageCreateParams.mipLevels             = imageParameters.mipLevels;
    imageCreateParams.arrayLayers           = 1;
    imageCreateParams.samples               = imageParameters.samples;
    imageCreateParams.tiling                = imageParameters.tiling;
    imageCreateParams.usage                 = imageParameters.usage;
    imageCreateParams.sharingMode           = imageParameters.sharingMode;
    imageCreateParams.queueFamilyIndexCount = imageParameters.queueFamilyCount;
    imageCreateParams.pQueueFamilyIndices   = imageParameters.queueFamilyNdxList;
    imageCreateParams.initialLayout         = imageParameters.initialLayout;

    image.image      = createImage(vkd, device, &imageCreateParams);
    image.allocation = allocator.allocate(getImageMemoryRequirements(vkd, device, *image.image), visibility);

    VK_CHECK(vkd.bindImageMemory(device, *image.image, image.allocation->getMemory(), image.allocation->getOffset()));

    componentMap.r = VK_COMPONENT_SWIZZLE_R;
    componentMap.g = VK_COMPONENT_SWIZZLE_G;
    componentMap.b = VK_COMPONENT_SWIZZLE_B;
    componentMap.a = VK_COMPONENT_SWIZZLE_A;

    subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
    subresourceRange.baseMipLevel   = 0;
    subresourceRange.levelCount     = imageParameters.mipLevels;
    subresourceRange.baseArrayLayer = 0;
    subresourceRange.layerCount     = 1;

    std::memset(&imageViewCreateInfo, 0xcd, sizeof(imageViewCreateInfo));
    imageViewCreateInfo.sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    imageViewCreateInfo.pNext            = nullptr;
    imageViewCreateInfo.flags            = 0;
    imageViewCreateInfo.image            = image.image.get();
    imageViewCreateInfo.viewType         = VK_IMAGE_VIEW_TYPE_2D;
    imageViewCreateInfo.format           = imageParameters.format;
    imageViewCreateInfo.components       = componentMap;
    imageViewCreateInfo.subresourceRange = subresourceRange;

    image.imageView = createImageView(vkd, device, &imageViewCreateInfo);

    std::memset(&imageBarrier, 0xcd, sizeof(imageBarrier));
    imageBarrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    imageBarrier.pNext               = nullptr;
    imageBarrier.srcAccessMask       = 0;
    imageBarrier.dstAccessMask       = imageParameters.barrierInputMask;
    imageBarrier.oldLayout           = imageParameters.initialLayout;
    imageBarrier.newLayout           = imageParameters.finalLayout;
    imageBarrier.srcQueueFamilyIndex = imageParameters.queueFamilyNdxList[0];
    imageBarrier.dstQueueFamilyIndex = imageParameters.queueFamilyNdxList[imageParameters.queueFamilyCount - 1];
    imageBarrier.image               = image.image.get();
    imageBarrier.subresourceRange    = subresourceRange;

    image.imageMemoryBarrier.push_back(imageBarrier);
}

struct RenderPassParameters
{
    VkFormat colorFormat;
    VkSampleCountFlagBits colorSamples;
};

void createColorOnlyRenderPass(const DeviceInterface &vkd, VkDevice device,
                               const RenderPassParameters &renderPassParameters, vk::Move<VkRenderPass> &renderPass)
{
    VkAttachmentDescription colorAttachmentDesc;
    VkAttachmentReference colorAttachmentRef;
    VkAttachmentReference stencilAttachmentRef;
    VkSubpassDescription subpassDesc;
    VkRenderPassCreateInfo renderPassParams;

    colorAttachmentDesc.flags          = 0;
    colorAttachmentDesc.format         = renderPassParameters.colorFormat;
    colorAttachmentDesc.samples        = renderPassParameters.colorSamples;
    colorAttachmentDesc.loadOp         = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachmentDesc.storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachmentDesc.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAttachmentDesc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAttachmentDesc.initialLayout  = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAttachmentDesc.finalLayout    = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    colorAttachmentRef.attachment = 0;
    colorAttachmentRef.layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    stencilAttachmentRef.attachment = VK_ATTACHMENT_UNUSED;
    stencilAttachmentRef.layout     = VK_IMAGE_LAYOUT_UNDEFINED;

    subpassDesc.flags                   = 0;
    subpassDesc.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpassDesc.inputAttachmentCount    = 0;
    subpassDesc.pInputAttachments       = nullptr;
    subpassDesc.colorAttachmentCount    = 1;
    subpassDesc.pColorAttachments       = &colorAttachmentRef;
    subpassDesc.pResolveAttachments     = nullptr;
    subpassDesc.pDepthStencilAttachment = &stencilAttachmentRef;
    subpassDesc.preserveAttachmentCount = 0;
    subpassDesc.pPreserveAttachments    = nullptr;

    std::memset(&renderPassParams, 0xcd, sizeof(renderPassParams));
    renderPassParams.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassParams.pNext           = nullptr;
    renderPassParams.flags           = 0;
    renderPassParams.attachmentCount = 1;
    renderPassParams.pAttachments    = &colorAttachmentDesc;
    renderPassParams.subpassCount    = 1;
    renderPassParams.pSubpasses      = &subpassDesc;
    renderPassParams.dependencyCount = 0;
    renderPassParams.pDependencies   = nullptr;

    renderPass = createRenderPass(vkd, device, &renderPassParams);
}

struct ShaderDescParams
{
    VkShaderModule shaderModule;
    VkShaderStageFlagBits stage;
};

struct VertexDesc
{
    uint32_t location;
    VkFormat format;
    uint32_t stride;
    uint32_t offset;
};

void createVertexInfo(const vector<VertexDesc> &vertexDesc, vector<VkVertexInputBindingDescription> &bindingList,
                      vector<VkVertexInputAttributeDescription> &attrList,
                      VkPipelineVertexInputStateCreateInfo &vertexInputState)
{
    for (vector<VertexDesc>::const_iterator vertDescIter = vertexDesc.begin(); vertDescIter != vertexDesc.end();
         vertDescIter++)
    {
        uint32_t bindingId = 0;
        VkVertexInputBindingDescription bindingDesc;
        VkVertexInputAttributeDescription attrDesc;

        bindingDesc.binding   = bindingId;
        bindingDesc.stride    = vertDescIter->stride;
        bindingDesc.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        bindingList.push_back(bindingDesc);

        attrDesc.location = vertDescIter->location;
        attrDesc.binding  = bindingId;
        attrDesc.format   = vertDescIter->format;
        attrDesc.offset   = vertDescIter->offset;
        attrList.push_back(attrDesc);

        bindingId++;
    }

    std::memset(&vertexInputState, 0xcd, sizeof(vertexInputState));
    vertexInputState.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputState.pNext                           = nullptr;
    vertexInputState.flags                           = 0u;
    vertexInputState.vertexBindingDescriptionCount   = (uint32_t)bindingList.size();
    vertexInputState.pVertexBindingDescriptions      = &bindingList[0];
    vertexInputState.vertexAttributeDescriptionCount = (uint32_t)attrList.size();
    vertexInputState.pVertexAttributeDescriptions    = &attrList[0];
}

void createCommandBuffer(const DeviceInterface &deviceInterface, const VkDevice device, const uint32_t queueFamilyNdx,
                         vk::Move<VkCommandBuffer> *commandBufferRef, vk::Move<VkCommandPool> *commandPoolRef)
{
    vk::Move<VkCommandPool> commandPool;
    VkCommandBufferAllocateInfo commandBufferInfo;
    VkCommandBuffer commandBuffer;

    commandPool = createCommandPool(deviceInterface, device, 0u, queueFamilyNdx);

    std::memset(&commandBufferInfo, 0xcd, sizeof(commandBufferInfo));
    commandBufferInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    commandBufferInfo.pNext              = nullptr;
    commandBufferInfo.commandPool        = commandPool.get();
    commandBufferInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandBufferInfo.commandBufferCount = 1;

    VK_CHECK(deviceInterface.allocateCommandBuffers(device, &commandBufferInfo, &commandBuffer));
    *commandBufferRef = vk::Move<VkCommandBuffer>(vk::check<VkCommandBuffer>(commandBuffer),
                                                  Deleter<VkCommandBuffer>(deviceInterface, device, commandPool.get()));
    *commandPoolRef   = commandPool;
}

void createFences(const DeviceInterface &deviceInterface, VkDevice device, bool signaled, uint32_t numFences,
                  VkFence *fence)
{
    VkFenceCreateInfo fenceState;
    VkFenceCreateFlags signalFlag = signaled ? VK_FENCE_CREATE_SIGNALED_BIT : 0;

    std::memset(&fenceState, 0xcd, sizeof(fenceState));
    fenceState.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceState.pNext = nullptr;
    fenceState.flags = signalFlag;

    for (uint32_t ndx = 0; ndx < numFences; ndx++)
        VK_CHECK(deviceInterface.createFence(device, &fenceState, nullptr, &fence[ndx]));
}

void destroyFences(const DeviceInterface &deviceInterface, VkDevice device, uint32_t numFences, VkFence *fence)
{
    for (uint32_t ndx = 0; ndx < numFences; ndx++)
        deviceInterface.destroyFence(device, fence[ndx], nullptr);
}

struct RenderInfo
{
    int32_t width;
    int32_t height;
    uint32_t vertexBufferSize;
    VkBuffer vertexBuffer;
    VkImage image;
    VkCommandBuffer commandBuffer;
    VkRenderPass renderPass;
    VkFramebuffer framebuffer;
    VkPipeline pipeline;
    uint32_t mipLevels;
    const uint32_t *queueFamilyNdxList;
    uint32_t queueFamilyNdxCount;
    bool waitEvent;
    VkEvent event;
    vector<VkImageMemoryBarrier> *barriers;
};

void recordRenderPass(const DeviceInterface &deviceInterface, const RenderInfo &renderInfo)
{
    const VkDeviceSize bindingOffset = 0;
    VkImageMemoryBarrier renderBarrier;

    if (renderInfo.waitEvent)
        deviceInterface.cmdWaitEvents(renderInfo.commandBuffer, 1, &renderInfo.event, VK_PIPELINE_STAGE_HOST_BIT,
                                      VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, nullptr, 0, nullptr, 0, nullptr);

    beginRenderPass(deviceInterface, renderInfo.commandBuffer, renderInfo.renderPass, renderInfo.framebuffer,
                    makeRect2D(0, 0, renderInfo.width, renderInfo.height), tcu::Vec4(0.0f, 0.0f, 1.0f, 1.0f));
    deviceInterface.cmdBindPipeline(renderInfo.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, renderInfo.pipeline);
    deviceInterface.cmdBindVertexBuffers(renderInfo.commandBuffer, 0u, 1u, &renderInfo.vertexBuffer, &bindingOffset);
    deviceInterface.cmdDraw(renderInfo.commandBuffer, renderInfo.vertexBufferSize, 1, 0, 0);
    endRenderPass(deviceInterface, renderInfo.commandBuffer);

    std::memset(&renderBarrier, 0xcd, sizeof(renderBarrier));
    renderBarrier.sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    renderBarrier.pNext                           = nullptr;
    renderBarrier.srcAccessMask                   = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    renderBarrier.dstAccessMask                   = VK_ACCESS_TRANSFER_READ_BIT;
    renderBarrier.oldLayout                       = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    renderBarrier.newLayout                       = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    renderBarrier.srcQueueFamilyIndex             = renderInfo.queueFamilyNdxList[0];
    renderBarrier.dstQueueFamilyIndex             = renderInfo.queueFamilyNdxList[renderInfo.queueFamilyNdxCount - 1];
    renderBarrier.image                           = renderInfo.image;
    renderBarrier.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
    renderBarrier.subresourceRange.baseMipLevel   = 0;
    renderBarrier.subresourceRange.levelCount     = renderInfo.mipLevels;
    renderBarrier.subresourceRange.baseArrayLayer = 0;
    renderBarrier.subresourceRange.layerCount     = 1;
    renderInfo.barriers->push_back(renderBarrier);
}

struct TransferInfo
{
    VkCommandBuffer commandBuffer;
    uint32_t width;
    uint32_t height;
    VkImage image;
    VkBuffer buffer;
    VkDeviceSize size;
    uint32_t mipLevel;
    VkOffset3D imageOffset;
    vector<VkBufferMemoryBarrier> *barriers;
};

void copyToCPU(const DeviceInterface &vkd, TransferInfo *transferInfo)
{
    VkBufferImageCopy copyState;

    copyState.bufferOffset                    = 0;
    copyState.bufferRowLength                 = transferInfo->width;
    copyState.bufferImageHeight               = transferInfo->height;
    copyState.imageSubresource.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
    copyState.imageSubresource.mipLevel       = transferInfo->mipLevel;
    copyState.imageSubresource.baseArrayLayer = 0;
    copyState.imageSubresource.layerCount     = 1;
    copyState.imageOffset                     = transferInfo->imageOffset;
    copyState.imageExtent.width               = (int32_t)(transferInfo->width);
    copyState.imageExtent.height              = (int32_t)(transferInfo->height);
    copyState.imageExtent.depth               = 1;

    vkd.cmdCopyImageToBuffer(transferInfo->commandBuffer, transferInfo->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                             transferInfo->buffer, 1, &copyState);

    {
        VkBufferMemoryBarrier bufferBarrier;
        std::memset(&bufferBarrier, 0xcd, sizeof(bufferBarrier));
        bufferBarrier.sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        bufferBarrier.pNext               = nullptr;
        bufferBarrier.srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT;
        bufferBarrier.dstAccessMask       = VK_ACCESS_HOST_READ_BIT;
        bufferBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bufferBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bufferBarrier.buffer              = transferInfo->buffer;
        bufferBarrier.offset              = 0;
        bufferBarrier.size                = transferInfo->size;
        transferInfo->barriers->push_back(bufferBarrier);
    }
}

struct TestContext
{
    const DeviceInterface &vkd;
    const VkDevice device;
    const uint32_t queueFamilyIndex;
    const BinaryCollection &binaryCollection;
    Allocator &allocator;
    de::SharedPtr<vk::ResourceInterface> resourceInterface;

    const tcu::Vec4 *vertices;
    uint32_t numVertices;
    tcu::IVec2 renderDimension;
    VkFence fences[2];
    VkDeviceSize renderSize;
    MovePtr<Allocation> renderReadBuffer;
    MovePtr<Allocation> vertexBufferAllocation;
    vk::Move<VkBuffer> vertexBuffer;
    vk::Move<VkBuffer> renderBuffer;
    bool waitEvent;
    VkEvent event;
    vk::Move<VkImage> image;
    vk::Move<VkImageView> imageView;
    vk::Move<VkFramebuffer> framebuffer;
    vk::Move<VkCommandPool> commandPool;
    vk::Move<VkCommandBuffer> cmdBuffer;
    vk::Move<VkRenderPass> renderPass;
    vk::Move<VkPipelineCache> pipelineCache;
    vk::Move<VkPipeline> pipeline;
    MovePtr<Allocation> imageAllocation;

    TestContext(const DeviceInterface &vkd_, const VkDevice device_, uint32_t queueFamilyIndex_,
                const BinaryCollection &binaryCollection_, Allocator &allocator_,
                de::SharedPtr<vk::ResourceInterface> resourceInterface_)
        : vkd(vkd_)
        , device(device_)
        , queueFamilyIndex(queueFamilyIndex_)
        , binaryCollection(binaryCollection_)
        , allocator(allocator_)
        , resourceInterface(resourceInterface_)
        , vertices(0)
        , numVertices(0)
        , renderSize(0)
        , waitEvent(false)
    {
        createFences(vkd, device, false, DE_LENGTH_OF_ARRAY(fences), fences);
    }

    ~TestContext()
    {
        destroyFences(vkd, device, DE_LENGTH_OF_ARRAY(fences), fences);
    }
};

void generateWork(TestContext &testContext)
{
    const DeviceInterface &deviceInterface = testContext.vkd;
    const uint32_t queueFamilyNdx          = testContext.queueFamilyIndex;

    // \note VkShaderModule is consumed by vkCreate*Pipelines() so it can be deleted
    //       as pipeline has been constructed.
    const vk::Unique<VkShaderModule> vertShaderModule(createShaderModule(deviceInterface, testContext.device,
                                                                         testContext.binaryCollection.get("glslvert"),
                                                                         (VkShaderModuleCreateFlags)0));

    const vk::Unique<VkShaderModule> fragShaderModule(createShaderModule(deviceInterface, testContext.device,
                                                                         testContext.binaryCollection.get("glslfrag"),
                                                                         (VkShaderModuleCreateFlags)0));
    const VkPipelineShaderStageCreateInfo shaderStageParams[] = {
        {
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            nullptr,
            (VkPipelineShaderStageCreateFlags)0,
            VK_SHADER_STAGE_VERTEX_BIT,
            *vertShaderModule,
            "main",
            nullptr,
        },
        {
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            nullptr,
            (VkPipelineShaderStageCreateFlags)0,
            VK_SHADER_STAGE_FRAGMENT_BIT,
            *fragShaderModule,
            "main",
            nullptr,
        }};

    vk::Move<VkPipelineLayout> layout;
    vector<ShaderDescParams> shaderDescParams;
    VertexDesc vertexDesc;
    vector<VertexDesc> vertexDescList;
    vector<VkVertexInputAttributeDescription> attrList;
    vector<VkBufferMemoryBarrier> bufferMemoryBarrier;
    uint32_t memoryBarrierNdx;
    uint32_t bufferMemoryBarrierNdx;
    uint32_t imageMemoryBarrierNdx;
    vector<VkVertexInputBindingDescription> bindingList;
    VkPipelineVertexInputStateCreateInfo vertexInputState;
    VkPipelineInputAssemblyStateCreateInfo inputAssemblyState;
    VkPipelineDepthStencilStateCreateInfo depthStencilState;
    VkPipelineColorBlendAttachmentState blendAttachment;
    VkPipelineColorBlendStateCreateInfo blendState;
    VkPipelineLayoutCreateInfo pipelineLayoutState;
    VkGraphicsPipelineCreateInfo pipelineState;
    VkPipelineCacheCreateInfo cacheState;
    VkViewport viewport;
    VkPipelineViewportStateCreateInfo viewportInfo;
    VkRect2D scissor;
    BufferParameters bufferParameters;
    Buffer buffer;
    RenderInfo renderInfo;
    ImageParameters imageParameters;
    Image image;
    VkPipelineRasterizationStateCreateInfo rasterState;
    VkPipelineMultisampleStateCreateInfo multisampleState;
    VkFramebufferCreateInfo fbState;
    VkCommandBufferBeginInfo commandBufRecordState;
    VkCommandBufferInheritanceInfo inheritanceInfo;
    RenderPassParameters renderPassParameters;
    TransferInfo transferInfo;
    vector<void *> barrierList;
    VkExtent3D extent;
    vector<VkMemoryBarrier> memoryBarriers;
    vector<VkBufferMemoryBarrier> bufferBarriers;
    vector<VkImageMemoryBarrier> imageBarriers;

    memoryBarrierNdx       = 0;
    bufferMemoryBarrierNdx = 0;
    imageMemoryBarrierNdx  = 0;
    buffer.memoryBarrier.resize(memoryBarrierNdx);
    bufferMemoryBarrier.resize(bufferMemoryBarrierNdx);
    image.imageMemoryBarrier.resize(imageMemoryBarrierNdx);

    memoryBarriers.resize(0);
    bufferBarriers.resize(0);
    imageBarriers.resize(0);

    bufferParameters.memory            = testContext.vertices;
    bufferParameters.size              = testContext.numVertices * sizeof(tcu::Vec4);
    bufferParameters.usage             = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    bufferParameters.sharingMode       = VK_SHARING_MODE_EXCLUSIVE;
    bufferParameters.queueFamilyCount  = 1;
    bufferParameters.queueFamilyIndex  = &queueFamilyNdx;
    bufferParameters.inputBarrierFlags = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
    createVulkanBuffer(deviceInterface, testContext.device, testContext.allocator, bufferParameters, buffer,
                       MemoryRequirement::HostVisible);
    testContext.vertexBufferAllocation = buffer.allocation;
    testContext.vertexBuffer           = buffer.buffer;

    bufferParameters.memory            = nullptr;
    bufferParameters.size              = testContext.renderSize;
    bufferParameters.usage             = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bufferParameters.sharingMode       = VK_SHARING_MODE_EXCLUSIVE;
    bufferParameters.queueFamilyCount  = 1;
    bufferParameters.queueFamilyIndex  = &queueFamilyNdx;
    bufferParameters.inputBarrierFlags = 0;
    createVulkanBuffer(deviceInterface, testContext.device, testContext.allocator, bufferParameters, buffer,
                       MemoryRequirement::HostVisible);
    testContext.renderReadBuffer = buffer.allocation;
    testContext.renderBuffer     = buffer.buffer;

    extent.width  = testContext.renderDimension.x();
    extent.height = testContext.renderDimension.y();
    extent.depth  = 1;

    imageParameters.imageType          = VK_IMAGE_TYPE_2D;
    imageParameters.format             = VK_FORMAT_R8G8B8A8_UNORM;
    imageParameters.extent3D           = extent;
    imageParameters.mipLevels          = 1;
    imageParameters.samples            = VK_SAMPLE_COUNT_1_BIT;
    imageParameters.tiling             = VK_IMAGE_TILING_OPTIMAL;
    imageParameters.usage              = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    imageParameters.sharingMode        = VK_SHARING_MODE_EXCLUSIVE;
    imageParameters.queueFamilyCount   = 1;
    imageParameters.queueFamilyNdxList = &queueFamilyNdx;
    imageParameters.initialLayout      = VK_IMAGE_LAYOUT_UNDEFINED;
    imageParameters.finalLayout        = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    imageParameters.barrierInputMask   = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    createVulkanImage(deviceInterface, testContext.device, testContext.allocator, imageParameters, image,
                      MemoryRequirement::Any);
    testContext.imageAllocation = image.allocation;
    testContext.image           = image.image;

    for (size_t ndx = 0; ndx < image.imageMemoryBarrier.size(); ++ndx)
        imageBarriers.push_back(image.imageMemoryBarrier[ndx]);

    renderPassParameters.colorFormat  = VK_FORMAT_R8G8B8A8_UNORM;
    renderPassParameters.colorSamples = VK_SAMPLE_COUNT_1_BIT;
    createColorOnlyRenderPass(deviceInterface, testContext.device, renderPassParameters, testContext.renderPass);

    vertexDesc.location = 0;
    vertexDesc.format   = VK_FORMAT_R32G32B32A32_SFLOAT;
    vertexDesc.stride   = sizeof(tcu::Vec4);
    vertexDesc.offset   = 0;
    vertexDescList.push_back(vertexDesc);

    createVertexInfo(vertexDescList, bindingList, attrList, vertexInputState);

    std::memset(&inputAssemblyState, 0xcd, sizeof(inputAssemblyState));
    inputAssemblyState.sType                  = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssemblyState.pNext                  = nullptr;
    inputAssemblyState.flags                  = 0u;
    inputAssemblyState.topology               = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssemblyState.primitiveRestartEnable = false;

    viewport.x        = 0;
    viewport.y        = 0;
    viewport.width    = (float)testContext.renderDimension.x();
    viewport.height   = (float)testContext.renderDimension.y();
    viewport.minDepth = 0;
    viewport.maxDepth = 1;

    scissor.offset.x      = 0;
    scissor.offset.y      = 0;
    scissor.extent.width  = testContext.renderDimension.x();
    scissor.extent.height = testContext.renderDimension.y();

    std::memset(&viewportInfo, 0xcd, sizeof(viewportInfo));
    viewportInfo.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportInfo.pNext         = nullptr;
    viewportInfo.flags         = 0;
    viewportInfo.viewportCount = 1;
    viewportInfo.pViewports    = &viewport;
    viewportInfo.scissorCount  = 1;
    viewportInfo.pScissors     = &scissor;

    std::memset(&rasterState, 0xcd, sizeof(rasterState));
    rasterState.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterState.pNext                   = nullptr;
    rasterState.flags                   = 0;
    rasterState.depthClampEnable        = VK_FALSE;
    rasterState.rasterizerDiscardEnable = VK_FALSE;
    rasterState.polygonMode             = VK_POLYGON_MODE_FILL;
    rasterState.cullMode                = VK_CULL_MODE_NONE;
    rasterState.frontFace               = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterState.depthBiasEnable         = VK_FALSE;
    rasterState.lineWidth               = 1;

    std::memset(&multisampleState, 0xcd, sizeof(multisampleState));
    multisampleState.sType                 = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampleState.pNext                 = nullptr;
    multisampleState.flags                 = 0;
    multisampleState.rasterizationSamples  = VK_SAMPLE_COUNT_1_BIT;
    multisampleState.sampleShadingEnable   = VK_FALSE;
    multisampleState.pSampleMask           = nullptr;
    multisampleState.alphaToCoverageEnable = VK_FALSE;
    multisampleState.alphaToOneEnable      = VK_FALSE;

    std::memset(&depthStencilState, 0xcd, sizeof(depthStencilState));
    depthStencilState.sType                 = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencilState.pNext                 = nullptr;
    depthStencilState.flags                 = 0;
    depthStencilState.depthTestEnable       = VK_FALSE;
    depthStencilState.depthWriteEnable      = VK_FALSE;
    depthStencilState.depthCompareOp        = VK_COMPARE_OP_ALWAYS;
    depthStencilState.depthBoundsTestEnable = VK_FALSE;
    depthStencilState.stencilTestEnable     = VK_FALSE;
    depthStencilState.front.failOp          = VK_STENCIL_OP_KEEP;
    depthStencilState.front.passOp          = VK_STENCIL_OP_KEEP;
    depthStencilState.front.depthFailOp     = VK_STENCIL_OP_KEEP;
    depthStencilState.front.compareOp       = VK_COMPARE_OP_ALWAYS;
    depthStencilState.front.compareMask     = 0u;
    depthStencilState.front.writeMask       = 0u;
    depthStencilState.front.reference       = 0u;
    depthStencilState.back                  = depthStencilState.front;

    std::memset(&blendAttachment, 0xcd, sizeof(blendAttachment));
    blendAttachment.blendEnable         = VK_FALSE;
    blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
    blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
    blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    blendAttachment.colorBlendOp        = VK_BLEND_OP_ADD;
    blendAttachment.alphaBlendOp        = VK_BLEND_OP_ADD;
    blendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    std::memset(&blendState, 0xcd, sizeof(blendState));
    blendState.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blendState.pNext           = nullptr;
    blendState.flags           = 0;
    blendState.logicOpEnable   = VK_FALSE;
    blendState.logicOp         = VK_LOGIC_OP_COPY;
    blendState.attachmentCount = 1;
    blendState.pAttachments    = &blendAttachment;

    std::memset(&pipelineLayoutState, 0xcd, sizeof(pipelineLayoutState));
    pipelineLayoutState.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutState.pNext                  = nullptr;
    pipelineLayoutState.flags                  = 0;
    pipelineLayoutState.setLayoutCount         = 0;
    pipelineLayoutState.pSetLayouts            = nullptr;
    pipelineLayoutState.pushConstantRangeCount = 0;
    pipelineLayoutState.pPushConstantRanges    = nullptr;
    layout = createPipelineLayout(deviceInterface, testContext.device, &pipelineLayoutState, nullptr);

    std::memset(&pipelineState, 0xcd, sizeof(pipelineState));
    pipelineState.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineState.pNext               = nullptr;
    pipelineState.flags               = 0;
    pipelineState.stageCount          = DE_LENGTH_OF_ARRAY(shaderStageParams);
    pipelineState.pStages             = &shaderStageParams[0];
    pipelineState.pVertexInputState   = &vertexInputState;
    pipelineState.pInputAssemblyState = &inputAssemblyState;
    pipelineState.pTessellationState  = nullptr;
    pipelineState.pViewportState      = &viewportInfo;
    pipelineState.pRasterizationState = &rasterState;
    pipelineState.pMultisampleState   = &multisampleState;
    pipelineState.pDepthStencilState  = &depthStencilState;
    pipelineState.pColorBlendState    = &blendState;
    pipelineState.pDynamicState       = nullptr;
    pipelineState.layout              = layout.get();
    pipelineState.renderPass          = testContext.renderPass.get();
    pipelineState.subpass             = 0;
    pipelineState.basePipelineHandle  = VK_NULL_HANDLE;
    pipelineState.basePipelineIndex   = 0;

    std::memset(&cacheState, 0xcd, sizeof(cacheState));
    cacheState.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    cacheState.pNext = nullptr;
#ifndef CTS_USES_VULKANSC
    cacheState.flags           = (VkPipelineCacheCreateFlags)0u;
    cacheState.initialDataSize = 0;
    cacheState.pInitialData    = nullptr;
#else
    cacheState.flags = VK_PIPELINE_CACHE_CREATE_READ_ONLY_BIT | VK_PIPELINE_CACHE_CREATE_USE_APPLICATION_STORAGE_BIT;
    cacheState.initialDataSize = testContext.resourceInterface->getCacheDataSize();
    cacheState.pInitialData    = testContext.resourceInterface->getCacheData();
#endif

    testContext.pipelineCache = createPipelineCache(deviceInterface, testContext.device, &cacheState);
    testContext.pipeline =
        createGraphicsPipeline(deviceInterface, testContext.device, testContext.pipelineCache.get(), &pipelineState);

    std::memset(&fbState, 0xcd, sizeof(fbState));
    fbState.sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbState.pNext           = nullptr;
    fbState.flags           = 0;
    fbState.renderPass      = testContext.renderPass.get();
    fbState.attachmentCount = 1;
    fbState.pAttachments    = &image.imageView.get();
    fbState.width           = (uint32_t)testContext.renderDimension.x();
    fbState.height          = (uint32_t)testContext.renderDimension.y();
    fbState.layers          = 1;

    testContext.framebuffer = createFramebuffer(deviceInterface, testContext.device, &fbState);
    testContext.imageView   = image.imageView;

    std::memset(&inheritanceInfo, 0xcd, sizeof(inheritanceInfo));
    inheritanceInfo.sType                = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
    inheritanceInfo.pNext                = nullptr;
    inheritanceInfo.renderPass           = testContext.renderPass.get();
    inheritanceInfo.subpass              = 0;
    inheritanceInfo.framebuffer          = *testContext.framebuffer;
    inheritanceInfo.occlusionQueryEnable = VK_FALSE;
    inheritanceInfo.queryFlags           = 0u;
    inheritanceInfo.pipelineStatistics   = 0u;

    std::memset(&commandBufRecordState, 0xcd, sizeof(commandBufRecordState));
    commandBufRecordState.sType            = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    commandBufRecordState.pNext            = nullptr;
    commandBufRecordState.flags            = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    commandBufRecordState.pInheritanceInfo = &inheritanceInfo;
    VK_CHECK(deviceInterface.beginCommandBuffer(testContext.cmdBuffer.get(), &commandBufRecordState));

    deviceInterface.cmdPipelineBarrier(
        testContext.cmdBuffer.get(), VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, false,
        (uint32_t)memoryBarriers.size(), (memoryBarriers.empty() ? nullptr : &memoryBarriers[0]),
        (uint32_t)bufferBarriers.size(), (bufferBarriers.empty() ? nullptr : &bufferBarriers[0]),
        (uint32_t)imageBarriers.size(), (imageBarriers.empty() ? nullptr : &imageBarriers[0]));

    memoryBarriers.resize(0);
    bufferBarriers.resize(0);
    imageBarriers.resize(0);

    renderInfo.width               = testContext.renderDimension.x();
    renderInfo.height              = testContext.renderDimension.y();
    renderInfo.vertexBufferSize    = testContext.numVertices;
    renderInfo.vertexBuffer        = testContext.vertexBuffer.get();
    renderInfo.image               = testContext.image.get();
    renderInfo.commandBuffer       = testContext.cmdBuffer.get();
    renderInfo.renderPass          = testContext.renderPass.get();
    renderInfo.framebuffer         = *testContext.framebuffer;
    renderInfo.pipeline            = *testContext.pipeline;
    renderInfo.mipLevels           = 1;
    renderInfo.queueFamilyNdxList  = &queueFamilyNdx;
    renderInfo.queueFamilyNdxCount = 1;
    renderInfo.waitEvent           = testContext.waitEvent;
    renderInfo.event               = testContext.event;
    renderInfo.barriers            = &imageBarriers;
    recordRenderPass(deviceInterface, renderInfo);

    deviceInterface.cmdPipelineBarrier(
        renderInfo.commandBuffer, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, false,
        (uint32_t)memoryBarriers.size(), (memoryBarriers.empty() ? nullptr : &memoryBarriers[0]),
        (uint32_t)bufferBarriers.size(), (bufferBarriers.empty() ? nullptr : &bufferBarriers[0]),
        (uint32_t)imageBarriers.size(), (imageBarriers.empty() ? nullptr : &imageBarriers[0]));

    memoryBarriers.resize(0);
    bufferBarriers.resize(0);
    imageBarriers.resize(0);

    transferInfo.commandBuffer = renderInfo.commandBuffer;
    transferInfo.width         = testContext.renderDimension.x();
    transferInfo.height        = testContext.renderDimension.y();
    transferInfo.image         = renderInfo.image;
    transferInfo.buffer        = testContext.renderBuffer.get();
    transferInfo.size          = testContext.renderSize;
    transferInfo.mipLevel      = 0;
    transferInfo.imageOffset.x = 0;
    transferInfo.imageOffset.y = 0;
    transferInfo.imageOffset.z = 0;
    transferInfo.barriers      = &bufferBarriers;
    copyToCPU(deviceInterface, &transferInfo);

    deviceInterface.cmdPipelineBarrier(
        transferInfo.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, false,
        (uint32_t)memoryBarriers.size(), (memoryBarriers.empty() ? nullptr : &memoryBarriers[0]),
        (uint32_t)bufferBarriers.size(), (bufferBarriers.empty() ? nullptr : &bufferBarriers[0]),
        (uint32_t)imageBarriers.size(), (imageBarriers.empty() ? nullptr : &imageBarriers[0]));

    memoryBarriers.resize(0);
    bufferBarriers.resize(0);
    imageBarriers.resize(0);

    endCommandBuffer(deviceInterface, transferInfo.commandBuffer);
}

tcu::TestStatus testFences(Context &context)
{
    TestLog &log                           = context.getTestContext().getLog();
    const DeviceInterface &deviceInterface = context.getDeviceInterface();
    const VkQueue queue                    = context.getUniversalQueue();
    const uint32_t queueFamilyIdx          = context.getUniversalQueueFamilyIndex();
    VkDevice device                        = context.getDevice();
    VkResult waitStatus;
    VkResult fenceStatus;
    TestContext testContext(deviceInterface, device, queueFamilyIdx, context.getBinaryCollection(),
                            context.getDefaultAllocator(), context.getResourceInterface());
    void *resultImage;

    const tcu::Vec4 vertices[] = {tcu::Vec4(0.5f, 0.5f, 0.0f, 1.0f), tcu::Vec4(-0.5f, 0.5f, 0.0f, 1.0f),
                                  tcu::Vec4(0.0f, -0.5f, 0.0f, 1.0f)};

    testContext.vertices        = vertices;
    testContext.numVertices     = DE_LENGTH_OF_ARRAY(vertices);
    testContext.renderDimension = tcu::IVec2(256, 256);
    testContext.renderSize      = sizeof(uint32_t) * testContext.renderDimension.x() * testContext.renderDimension.y();

    createCommandBuffer(deviceInterface, device, queueFamilyIdx, &testContext.cmdBuffer, &testContext.commandPool);
    generateWork(testContext);

    // Default status is unsignaled
    fenceStatus = deviceInterface.getFenceStatus(device, testContext.fences[0]);
    if (fenceStatus != VK_NOT_READY)
    {
        log << TestLog::Message << "testSynchronizationPrimitives fence 0 should be reset but status is "
            << getResultName(fenceStatus) << TestLog::EndMessage;
        return tcu::TestStatus::fail("Fence in incorrect state");
    }
    fenceStatus = deviceInterface.getFenceStatus(device, testContext.fences[1]);
    if (fenceStatus != VK_NOT_READY)
    {
        log << TestLog::Message << "testSynchronizationPrimitives fence 1 should be reset but status is "
            << getResultName(fenceStatus) << TestLog::EndMessage;
        return tcu::TestStatus::fail("Fence in incorrect state");
    }

    VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0u,     nullptr, nullptr, 1u,
                            &testContext.cmdBuffer.get(),  0,       nullptr};
    VK_CHECK(deviceInterface.queueSubmit(queue, 1, &submitInfo, testContext.fences[0]));

    // Wait with timeout = 0
    waitStatus = deviceInterface.waitForFences(device, 1, &testContext.fences[0], true, 0u);
    if (waitStatus != VK_SUCCESS && waitStatus != VK_TIMEOUT)
    {
        // Will most likely end with VK_TIMEOUT
        log << TestLog::Message << "testSynchPrimitives failed to wait for a single fence" << TestLog::EndMessage;
        return tcu::TestStatus::fail("Failed to wait for a single fence");
    }

    // Wait with a reasonable timeout
    waitStatus = deviceInterface.waitForFences(device, 1, &testContext.fences[0], true, DEFAULT_TIMEOUT);
    if (waitStatus != VK_SUCCESS && waitStatus != VK_TIMEOUT)
    {
        // \note Wait can end with a timeout if DEFAULT_TIMEOUT is not sufficient
        log << TestLog::Message << "testSynchPrimitives failed to wait for a single fence" << TestLog::EndMessage;
        return tcu::TestStatus::fail("Failed to wait for a single fence");
    }

    // Wait for work on fences[0] to actually complete
    waitStatus =
        deviceInterface.waitForFences(device, 1, &testContext.fences[0], true, std::numeric_limits<uint64_t>::max());
    if (waitStatus != VK_SUCCESS)
    {
        log << TestLog::Message << "testSynchPrimitives failed to wait for a fence" << TestLog::EndMessage;
        return tcu::TestStatus::fail("failed to wait for a fence");
    }

    // Wait until timeout on a fence that has not been submitted
    waitStatus = deviceInterface.waitForFences(device, 1, &testContext.fences[1], true, 1);
    if (waitStatus != VK_TIMEOUT)
    {
        log << TestLog::Message << "testSyncPrimitives failed to timeout on wait for single fence"
            << TestLog::EndMessage;
        return tcu::TestStatus::fail("failed to timeout on wait for single fence");
    }

    // Check that the fence is signaled after the wait
    fenceStatus = deviceInterface.getFenceStatus(device, testContext.fences[0]);
    if (fenceStatus != VK_SUCCESS)
    {
        log << TestLog::Message << "testSynchronizationPrimitives fence should be signaled but status is "
            << getResultName(fenceStatus) << TestLog::EndMessage;
        return tcu::TestStatus::fail("Fence in incorrect state");
    }

    invalidateAlloc(deviceInterface, device, *testContext.renderReadBuffer);
    resultImage = testContext.renderReadBuffer->getHostPtr();

    log << TestLog::Image(
        "result", "result",
        tcu::ConstPixelBufferAccess(tcu::TextureFormat(tcu::TextureFormat::RGBA, tcu::TextureFormat::UNORM_INT8),
                                    testContext.renderDimension.x(), testContext.renderDimension.y(), 1, resultImage));

    return TestStatus::pass("synchronization-fences passed");
}

tcu::TestStatus testSemaphores(Context &context, SemaphoreTestConfig config)
{
    TestLog &log        = context.getTestContext().getLog();
    const auto instance = InstanceWrapper(context);
    uint32_t queueFamilyIdx;
    bool isTimelineSemaphore(config.semaphoreType == VK_SEMAPHORE_TYPE_TIMELINE);
    const DeviceWrapper device(createTestDevice(context, config, instance, &queueFamilyIdx));
    const DeviceInterface &deviceDriver = device.getDriver();
    vk::Allocator &allocator            = device.getAllocator();
    const VkQueue queue[2]              = {getDeviceQueue(deviceDriver, *device, queueFamilyIdx, 0),
                                           getDeviceQueue(deviceDriver, *device, queueFamilyIdx, 1)};
    VkResult testStatus;
    TestContext testContext1(deviceDriver, device, queueFamilyIdx, context.getBinaryCollection(), allocator,
                             context.getResourceInterface());
    TestContext testContext2(deviceDriver, device, queueFamilyIdx, context.getBinaryCollection(), allocator,
                             context.getResourceInterface());
    Unique<VkSemaphore> semaphore(createSemaphoreType(deviceDriver, *device, config.semaphoreType));
    VkSemaphoreSubmitInfoKHR waitSemaphoreSubmitInfo =
        makeCommonSemaphoreSubmitInfo(*semaphore, 1u, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT_KHR);
    VkSemaphoreSubmitInfoKHR signalSemaphoreSubmitInfo =
        makeCommonSemaphoreSubmitInfo(*semaphore, 1u, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT_KHR);

    const tcu::Vec4 vertices1[] = {tcu::Vec4(0.5f, 0.5f, 0.0f, 1.0f), tcu::Vec4(-0.5f, 0.5f, 0.0f, 1.0f),
                                   tcu::Vec4(0.0f, -0.5f, 0.0f, 1.0f)};

    const tcu::Vec4 vertices2[] = {tcu::Vec4(-0.5f, -0.5f, 0.0f, 1.0f), tcu::Vec4(+0.5f, -0.5f, 0.0f, 1.0f),
                                   tcu::Vec4(0.0f, +0.5f, 0.0f, 1.0f)};

    testContext1.vertices        = vertices1;
    testContext1.numVertices     = DE_LENGTH_OF_ARRAY(vertices1);
    testContext1.renderDimension = tcu::IVec2(256, 256);
    testContext1.renderSize = sizeof(uint32_t) * testContext1.renderDimension.x() * testContext1.renderDimension.y();

    testContext2.vertices        = vertices2;
    testContext2.numVertices     = DE_LENGTH_OF_ARRAY(vertices2);
    testContext2.renderDimension = tcu::IVec2(256, 256);
    testContext2.renderSize = sizeof(uint32_t) * testContext2.renderDimension.x() * testContext2.renderDimension.y();

    createCommandBuffer(deviceDriver, device, queueFamilyIdx, &testContext1.cmdBuffer, &testContext1.commandPool);
    generateWork(testContext1);

    createCommandBuffer(deviceDriver, device, queueFamilyIdx, &testContext2.cmdBuffer, &testContext2.commandPool);
    generateWork(testContext2);

    {
        VkCommandBufferSubmitInfoKHR commandBufferSubmitInfo =
            makeCommonCommandBufferSubmitInfo(testContext1.cmdBuffer.get());
        SynchronizationWrapperPtr synchronizationWrapper =
            getSynchronizationWrapper(config.synchronizationType, deviceDriver, isTimelineSemaphore);
        synchronizationWrapper->addSubmitInfo(
            0u,                         // uint32_t                                waitSemaphoreInfoCount
            nullptr,                    // const VkSemaphoreSubmitInfoKHR*        pWaitSemaphoreInfos
            1u,                         // uint32_t                                commandBufferInfoCount
            &commandBufferSubmitInfo,   // const VkCommandBufferSubmitInfoKHR*    pCommandBufferInfos
            1u,                         // uint32_t                                signalSemaphoreInfoCount
            &signalSemaphoreSubmitInfo, // const VkSemaphoreSubmitInfoKHR*        pSignalSemaphoreInfos
            false, isTimelineSemaphore);

        VK_CHECK(synchronizationWrapper->queueSubmit(queue[0], testContext1.fences[0]));
    }

    testStatus =
        deviceDriver.waitForFences(device, 1, &testContext1.fences[0], true, std::numeric_limits<uint64_t>::max());
    if (testStatus != VK_SUCCESS)
    {
        log << TestLog::Message << "testSynchPrimitives failed to wait for a set fence" << TestLog::EndMessage;
        return tcu::TestStatus::fail("failed to wait for a set fence");
    }

    invalidateAlloc(deviceDriver, device, *testContext1.renderReadBuffer);
    void *resultImage = testContext1.renderReadBuffer->getHostPtr();

    log << TestLog::Image("result", "result",
                          tcu::ConstPixelBufferAccess(
                              tcu::TextureFormat(tcu::TextureFormat::RGBA, tcu::TextureFormat::UNORM_INT8),
                              testContext1.renderDimension.x(), testContext1.renderDimension.y(), 1, resultImage));

    // The difference between the second submit info is that it will use a unique cmd buffer.
    // First submit signals a semaphore but not wait on a semaphore, the other waits on the
    // semaphore but not signal it.
    {
        VkCommandBufferSubmitInfoKHR commandBufferSubmitInfo =
            makeCommonCommandBufferSubmitInfo(testContext2.cmdBuffer.get());
        SynchronizationWrapperPtr synchronizationWrapper =
            getSynchronizationWrapper(config.synchronizationType, deviceDriver, isTimelineSemaphore);
        synchronizationWrapper->addSubmitInfo(
            1u,                       // uint32_t                                waitSemaphoreInfoCount
            &waitSemaphoreSubmitInfo, // const VkSemaphoreSubmitInfoKHR*        pWaitSemaphoreInfos
            1u,                       // uint32_t                                commandBufferInfoCount
            &commandBufferSubmitInfo, // const VkCommandBufferSubmitInfoKHR*    pCommandBufferInfos
            0u,                       // uint32_t                                signalSemaphoreInfoCount
            nullptr,                  // const VkSemaphoreSubmitInfoKHR*        pSignalSemaphoreInfos
            isTimelineSemaphore);

        VK_CHECK(synchronizationWrapper->queueSubmit(queue[1], testContext2.fences[0]));
    }

    testStatus =
        deviceDriver.waitForFences(device, 1, &testContext2.fences[0], true, std::numeric_limits<uint64_t>::max());
    if (testStatus != VK_SUCCESS)
    {
        log << TestLog::Message << "testSynchPrimitives failed to wait for a set fence" << TestLog::EndMessage;
        return tcu::TestStatus::fail("failed to wait for a set fence");
    }

    invalidateAlloc(deviceDriver, device, *testContext2.renderReadBuffer);
    resultImage = testContext2.renderReadBuffer->getHostPtr();

    log << TestLog::Image("result", "result",
                          tcu::ConstPixelBufferAccess(
                              tcu::TextureFormat(tcu::TextureFormat::RGBA, tcu::TextureFormat::UNORM_INT8),
                              testContext2.renderDimension.x(), testContext2.renderDimension.y(), 1, resultImage));

    return tcu::TestStatus::pass("synchronization-semaphores passed");
}

void checkSupport(Context &context, SemaphoreTestConfig config)
{
    if (config.semaphoreType == VK_SEMAPHORE_TYPE_TIMELINE)
        context.requireDeviceFunctionality("VK_KHR_timeline_semaphore");
    if (!context.getTimelineSemaphoreFeatures().timelineSemaphore)
        TCU_THROW(NotSupportedError, "Timeline semaphore not supported");
    if (config.synchronizationType == SynchronizationType::SYNCHRONIZATION2)
        context.requireDeviceFunctionality("VK_KHR_synchronization2");
}

enum class FamilyType
{
    IGNORED = 0,
    EXTERNAL,
    FOREIGN,
    ARBITRARY,
};

uint32_t getQueueFamilyIndex(FamilyType type)
{
    uint32_t index = 0u;

    switch (type)
    {
    case FamilyType::IGNORED:
        index = VK_QUEUE_FAMILY_IGNORED;
        break;
    case FamilyType::EXTERNAL:
        index = VK_QUEUE_FAMILY_EXTERNAL;
        break;
    case FamilyType::FOREIGN:
        index = VK_QUEUE_FAMILY_FOREIGN_EXT;
        break;
    case FamilyType::ARBITRARY:
        index = 0xDEADBEEFu;
        break;
    default:
        DE_ASSERT(false);
        break;
    }

    return index;
}

void checkQueueFamilyTypeSupport(Context &context, FamilyType type)
{
    if (type == FamilyType::EXTERNAL)
        context.requireDeviceFunctionality("VK_KHR_external_memory");
    else if (type == FamilyType::FOREIGN)
        context.requireDeviceFunctionality("VK_EXT_queue_family_foreign");
}

struct IgnoreQueueFamilyBufferParams
{
    FamilyType familyType;
    bool sync2;
};

using IgnoreQueueFamilyImageParams = IgnoreQueueFamilyBufferParams;

void checkQueueFamilyTypeBufferSupport(Context &context, IgnoreQueueFamilyBufferParams params)
{
    checkQueueFamilyTypeSupport(context, params.familyType);
    if (params.sync2)
        context.requireDeviceFunctionality("VK_KHR_synchronization2");
}

void checkQueueFamilyTypeImageSupport(Context &context, IgnoreQueueFamilyImageParams params)
{
    checkQueueFamilyTypeBufferSupport(context, params);
}

tcu::Vec4 getQueueFamilyTypeClearColor()
{
    static tcu::Vec4 clearColor(0.0f, 0.0f, 0.0f, 1.0f);
    return clearColor;
}

tcu::Vec4 getQueueFamilyTypeGeomColor()
{
    static tcu::Vec4 geomColor(0.0f, 0.0f, 1.0f, 1.0f);
    return geomColor;
}

void initQueueFamilyTypePrograms(vk::SourceCollections &dst, IgnoreQueueFamilyImageParams)
{
    std::ostringstream vert;
    vert << "#version 460\n"
         << "vec2 positions[3] = vec2[](\n"
         << "    vec2(-1.0, -1.0),\n"
         << "    vec2( 3.0, -1.0),\n"
         << "    vec2(-1.0,  3.0)\n"
         << ");\n"
         << "void main (void) {\n"
         << "    gl_Position = vec4(positions[gl_VertexIndex % 3], 0.0, 1.0);\n"
         << "}\n";
    dst.glslSources.add("vert") << glu::VertexSource(vert.str());

    std::ostringstream frag;
    frag << "#version 460\n"
         << "layout (location=0) out vec4 outColor;\n"
         << "void main(void) {\n"
         << "    outColor = vec4" << getQueueFamilyTypeGeomColor() << ";\n"
         << "}\n";
    dst.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

tcu::TestStatus ignoreQueueFamilyTypeBuffer(Context &context, IgnoreQueueFamilyBufferParams params)
{
    const auto ctx = context.getContextCommonData();

    const auto bufferItemCount = 64u;
    std::vector<uint32_t> bufferData(bufferItemCount, 0u);

    const auto bufferSize       = static_cast<VkDeviceSize>(de::dataSize(bufferData));
    const auto bufferUsage      = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    const auto bufferCreateInfo = makeBufferCreateInfo(bufferSize, bufferUsage);
    BufferWithMemory buffer(ctx.vkd, ctx.device, ctx.allocator, bufferCreateInfo, HostIntent::R);
    {
        auto &alloc = buffer.getAllocation();
        memset(alloc.getHostPtr(), 0, de::dataSize(bufferData));
        flushAlloc(ctx.vkd, ctx.device, alloc);
    }

    CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    const uint32_t bufferValue        = 0xAABBCCDDu;
    const uint32_t barrierFamilyIndex = getQueueFamilyIndex(params.familyType);

    beginCommandBuffer(ctx.vkd, cmdBuffer);
    ctx.vkd.cmdFillBuffer(cmdBuffer, *buffer, 0ull, VK_WHOLE_SIZE, bufferValue);
    if (params.sync2)
    {
        const VkBufferMemoryBarrier2 barrier{
            VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
            nullptr,
            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_HOST_BIT,
            VK_ACCESS_2_HOST_READ_BIT,
            barrierFamilyIndex,
            barrierFamilyIndex,
            *buffer,
            0ull,
            VK_WHOLE_SIZE,
        };
        const VkDependencyInfo dependencyInfo{
            VK_STRUCTURE_TYPE_DEPENDENCY_INFO, nullptr, 0u, 0u, nullptr, 1u, &barrier, 0u, nullptr,
        };
#ifndef CTS_USES_VULKANSC
        ctx.vkd.cmdPipelineBarrier2(cmdBuffer, &dependencyInfo);
#else
        ctx.vkd.cmdPipelineBarrier2KHR(cmdBuffer, &dependencyInfo);
#endif // CTS_USES_VULKANSC
    }
    else
    {
        const VkBufferMemoryBarrier barrier{
            VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            nullptr,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_HOST_READ_BIT,
            barrierFamilyIndex,
            barrierFamilyIndex,
            *buffer,
            0ull,
            VK_WHOLE_SIZE,
        };
        ctx.vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                   nullptr, 1u, &barrier, 0u, nullptr);
    }
    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    // Verify buffer.
    std::vector<uint32_t> referenceValues(bufferData.size(), bufferValue);
    {
        auto &alloc = buffer.getAllocation();
        invalidateAlloc(ctx.vkd, ctx.device, alloc);
        memcpy(de::dataOrNull(bufferData), alloc.getHostPtr(), de::dataSize(bufferData));
    }

    auto &log = context.getTestContext().getLog();
    bool fail = false;

    for (uint32_t i = 0u; i < de::sizeU32(bufferData); ++i)
    {
        const auto res = bufferData.at(i);
        const auto ref = referenceValues.at(i);

        if (res != ref)
        {
            std::ostringstream msg;
            msg << "Unexpected value found at position " << i << ": expected " << ref << " but found " << res;
            log << tcu::TestLog::Message << msg.str() << tcu::TestLog::EndMessage;
            fail = true;
        }
    }

    if (fail)
        TCU_FAIL("Unexpected values found in output buffer; check log for details --");

    return tcu::TestStatus::pass("Pass");
}

tcu::TestStatus ignoreQueueFamilyTypeImage(Context &context, IgnoreQueueFamilyImageParams params)
{
    const auto ctx = context.getContextCommonData();
    const tcu::IVec3 extent(1, 1, 1);
    const auto extentVk = makeExtent3D(extent);
    const auto format   = VK_FORMAT_R8G8B8A8_UNORM;
    const auto imageUsage =
        (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    const auto constructionType       = PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC;
    const auto vertexCount            = 3u; // See frag shader.
    const uint32_t barrierFamilyIndex = getQueueFamilyIndex(params.familyType);

    ImageWithBuffer image(ctx.vkd, ctx.device, ctx.allocator, extentVk, format, imageUsage, VK_IMAGE_TYPE_2D);
    const auto imageSRR = makeDefaultImageSubresourceRange();
    const auto imageSRL = makeDefaultImageSubresourceLayers();

    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    const std::vector<VkViewport> viewports(1u, makeViewport(extent));
    const std::vector<VkRect2D> scissors(1u, makeRect2D(extent));

    PipelineLayoutWrapper pipelineLayout(constructionType, ctx.vkd, ctx.device);
    RenderPassWrapper renderPass(constructionType, ctx.vkd, ctx.device, format, VK_FORMAT_UNDEFINED,
                                 VK_ATTACHMENT_LOAD_OP_LOAD);
    renderPass.createFramebuffer(ctx.vkd, ctx.device, image.getImage(), image.getImageView(), extentVk.width,
                                 extentVk.height);

    const auto &binaries = context.getBinaryCollection();
    ShaderWrapper vertShader(ctx.vkd, ctx.device, binaries.get("vert"));
    ShaderWrapper fragShader(ctx.vkd, ctx.device, binaries.get("frag"));

    GraphicsPipelineWrapper pipeline(ctx.vki, ctx.vkd, ctx.physicalDevice, ctx.device, context.getDeviceExtensions(),
                                     constructionType);
    pipeline.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
        .setDefaultRasterizationState()
        .setDefaultDepthStencilState()
        .setDefaultMultisampleState()
        .setDefaultColorBlendState()
        .setupVertexInputState(&vertexInputState)
        .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, renderPass.get(), 0u, vertShader)
        .setupFragmentShaderState(pipelineLayout, renderPass.get(), 0u, fragShader)
        .setupFragmentOutputState(renderPass.get(), 0u)
        .buildPipeline();

    CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    beginCommandBuffer(ctx.vkd, cmdBuffer);

    // Transition image from undefined to color attachment optimal after clearing it.
    if (params.sync2)
    {
        const VkImageMemoryBarrier2 barrier{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            nullptr,
            VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
            0u,
            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            barrierFamilyIndex,
            barrierFamilyIndex,
            image.getImage(),
            imageSRR,
        };
        const VkDependencyInfo dependencyInfo{
            VK_STRUCTURE_TYPE_DEPENDENCY_INFO, nullptr, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier,
        };
#ifndef CTS_USES_VULKANSC
        ctx.vkd.cmdPipelineBarrier2(cmdBuffer, &dependencyInfo);
#else
        ctx.vkd.cmdPipelineBarrier2KHR(cmdBuffer, &dependencyInfo);
#endif // CTS_USES_VULKANSC
    }
    else
    {
        const VkImageMemoryBarrier barrier{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            nullptr,
            0u,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            barrierFamilyIndex,
            barrierFamilyIndex,
            image.getImage(),
            imageSRR,
        };
        ctx.vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u,
                                   nullptr, 0u, nullptr, 1u, &barrier);
    }

    const auto clearColor = makeClearValueColorVec4(getQueueFamilyTypeClearColor());
    ctx.vkd.cmdClearColorImage(cmdBuffer, image.getImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearColor.color, 1u,
                               &imageSRR);

    if (params.sync2)
    {
        const VkImageMemoryBarrier2 barrier{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            nullptr,
            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            (VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            barrierFamilyIndex,
            barrierFamilyIndex,
            image.getImage(),
            imageSRR,
        };
        const VkDependencyInfo dependencyInfo{
            VK_STRUCTURE_TYPE_DEPENDENCY_INFO, nullptr, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier,
        };
#ifndef CTS_USES_VULKANSC
        ctx.vkd.cmdPipelineBarrier2(cmdBuffer, &dependencyInfo);
#else
        ctx.vkd.cmdPipelineBarrier2KHR(cmdBuffer, &dependencyInfo);
#endif // CTS_USES_VULKANSC
    }
    else
    {
        const VkImageMemoryBarrier barrier{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            nullptr,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT),
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            barrierFamilyIndex,
            barrierFamilyIndex,
            image.getImage(),
            imageSRR,
        };
        ctx.vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u,
                                   &barrier);
    }

    renderPass.begin(ctx.vkd, cmdBuffer, scissors.at(0u));
    pipeline.bind(cmdBuffer);
    ctx.vkd.cmdDraw(cmdBuffer, vertexCount, 1u, 0u, 0u);
    renderPass.end(ctx.vkd, cmdBuffer);

    // Transition image to the transfer src optimal layout and copy it out.
    if (params.sync2)
    {
        const VkImageMemoryBarrier2 barrier{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            nullptr,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            barrierFamilyIndex,
            barrierFamilyIndex,
            image.getImage(),
            imageSRR,
        };
        const VkDependencyInfo dependencyInfo{
            VK_STRUCTURE_TYPE_DEPENDENCY_INFO, nullptr, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier,
        };
#ifndef CTS_USES_VULKANSC
        ctx.vkd.cmdPipelineBarrier2(cmdBuffer, &dependencyInfo);
#else
        ctx.vkd.cmdPipelineBarrier2KHR(cmdBuffer, &dependencyInfo);
#endif // CTS_USES_VULKANSC
    }
    else
    {
        const VkImageMemoryBarrier barrier{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            nullptr,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_ACCESS_TRANSFER_READ_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            barrierFamilyIndex,
            barrierFamilyIndex,
            image.getImage(),
            imageSRR,
        };
        ctx.vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                   VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier);
    }

    const VkBufferImageCopy copyRegion{
        0ull, 0u, 0u, imageSRL, makeOffset3D(0, 0, 0), extentVk,
    };
    ctx.vkd.cmdCopyImageToBuffer(cmdBuffer, image.getImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.getBuffer(),
                                 1u, &copyRegion);

    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    auto &bufferAlloc = image.getBufferAllocation();
    invalidateAlloc(ctx.vkd, ctx.device, bufferAlloc);

    // Reference.
    const auto tcuFormat = mapVkFormat(format);
    tcu::TextureLevel refLevel(tcuFormat, extent.x(), extent.y(), extent.z());
    tcu::PixelBufferAccess reference = refLevel.getAccess();
    tcu::clear(reference, getQueueFamilyTypeGeomColor());

    // Result.
    tcu::ConstPixelBufferAccess result(tcuFormat, extent, bufferAlloc.getHostPtr());

    auto &log = context.getTestContext().getLog();
    const tcu::Vec4 threshold(0.0f, 0.0f, 0.0f, 0.0f);

    if (!tcu::floatThresholdCompare(log, "Result", "", reference, result, threshold, COMPARE_LOG_ON_ERROR))
        TCU_FAIL("Unexpected result in color buffer; check log for details");

    return tcu::TestStatus::pass("Pass");
}

tcu::TestStatus externalQueueFamilyImageBarrier(Context &context, IgnoreQueueFamilyImageParams)
{
    const auto ctx = context.getContextCommonData();
    const tcu::IVec3 extent(16, 16, 1);
    const auto extentVk = makeExtent3D(extent);
    const auto format   = VK_FORMAT_R8G8B8A8_UNORM;
    const auto imageUsage =
        (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);

    ImageWithBuffer image(ctx.vkd, ctx.device, ctx.allocator, extentVk, format, imageUsage, VK_IMAGE_TYPE_2D);

    CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    beginCommandBuffer(ctx.vkd, cmdBuffer);

    VkImageMemoryBarrier imageBarrier = initVulkanStructure();
    imageBarrier.srcAccessMask        = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    imageBarrier.dstAccessMask        = VK_ACCESS_SHADER_READ_BIT;
    imageBarrier.oldLayout            = VK_IMAGE_LAYOUT_UNDEFINED;
    imageBarrier.newLayout            = VK_IMAGE_LAYOUT_GENERAL;
    imageBarrier.srcQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
    imageBarrier.dstQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
    imageBarrier.image                = image.getImage();
    imageBarrier.subresourceRange     = makeDefaultImageSubresourceRange();

    ctx.vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 0u, nullptr, 0u,
                               nullptr, 1u, &imageBarrier);

    imageBarrier.srcAccessMask       = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    imageBarrier.dstAccessMask       = 0u;
    imageBarrier.oldLayout           = VK_IMAGE_LAYOUT_GENERAL;
    imageBarrier.newLayout           = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    imageBarrier.srcQueueFamilyIndex = ctx.qfIndex;
    imageBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    ctx.vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0u,
                               0u, nullptr, 0u, nullptr, 1u, &imageBarrier);

    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    return tcu::TestStatus::pass("Pass");
}

const struct
{
    FamilyType familyType;
    const char *name;
} kFamilyTypeCases[] = {
    {FamilyType::IGNORED, "ignored"},
    {FamilyType::EXTERNAL, "external"},
    {FamilyType::FOREIGN, "foreign"},
    {FamilyType::ARBITRARY, "arbitrary"},
};

} // namespace

tcu::TestCaseGroup *createSmokeTests(tcu::TestContext &textCtx)
{
    SynchronizationType type(SynchronizationType::LEGACY);
    de::MovePtr<tcu::TestCaseGroup> smokeTests(new tcu::TestCaseGroup(textCtx, "smoke"));

    addFunctionCaseWithPrograms(smokeTests.get(), "fences", buildShaders, testFences);
    addFunctionCaseWithPrograms(smokeTests.get(), "binary_semaphores", checkSupport, initShaders, testSemaphores,
                                SemaphoreTestConfig{type, VK_SEMAPHORE_TYPE_BINARY});
    addFunctionCaseWithPrograms(smokeTests.get(), "timeline_semaphores", checkSupport, initShaders, testSemaphores,
                                SemaphoreTestConfig{type, VK_SEMAPHORE_TYPE_TIMELINE});

    for (const auto &familyTypeCase : kFamilyTypeCases)
    {
        const auto testName = std::string("queue_type_ignore_buffer_") + familyTypeCase.name;
        const IgnoreQueueFamilyBufferParams params{familyTypeCase.familyType, false};
        addFunctionCase(smokeTests.get(), testName.c_str(), checkQueueFamilyTypeBufferSupport,
                        ignoreQueueFamilyTypeBuffer, params);
    }

    for (const auto &familyTypeCase : kFamilyTypeCases)
    {
        const auto testName = std::string("queue_type_ignore_image_") + familyTypeCase.name;
        const IgnoreQueueFamilyImageParams params{familyTypeCase.familyType, false};
        addFunctionCaseWithPrograms(smokeTests.get(), testName.c_str(), checkQueueFamilyTypeImageSupport,
                                    initQueueFamilyTypePrograms, ignoreQueueFamilyTypeImage, params);
    }

    {
        const IgnoreQueueFamilyImageParams params{FamilyType::EXTERNAL, false};
        addFunctionCase(smokeTests.get(), "queue_type_image_barrier_external", checkQueueFamilyTypeImageSupport,
                        externalQueueFamilyImageBarrier, params);
    }

    addNonGraphicsSmokeTests(smokeTests.get(), type);

    return smokeTests.release();
}

tcu::TestCaseGroup *createSynchronization2SmokeTests(tcu::TestContext &textCtx)
{
    SynchronizationType type(SynchronizationType::SYNCHRONIZATION2);
    de::MovePtr<tcu::TestCaseGroup> smokeTests(new tcu::TestCaseGroup(textCtx, "smoke"));

    addFunctionCaseWithPrograms(smokeTests.get(), "binary_semaphores", checkSupport, initShaders, testSemaphores,
                                SemaphoreTestConfig{type, VK_SEMAPHORE_TYPE_BINARY});
    addFunctionCaseWithPrograms(smokeTests.get(), "timeline_semaphores", checkSupport, initShaders, testSemaphores,
                                SemaphoreTestConfig{type, VK_SEMAPHORE_TYPE_TIMELINE});

    for (const auto &familyTypeCase : kFamilyTypeCases)
    {
        const auto testName = std::string("queue_type_ignore_buffer_") + familyTypeCase.name;
        const IgnoreQueueFamilyBufferParams params{familyTypeCase.familyType, true};
        addFunctionCase(smokeTests.get(), testName.c_str(), checkQueueFamilyTypeBufferSupport,
                        ignoreQueueFamilyTypeBuffer, params);
    }

    for (const auto &familyTypeCase : kFamilyTypeCases)
    {
        const auto testName = std::string("queue_type_ignore_image_") + familyTypeCase.name;
        const IgnoreQueueFamilyImageParams params{familyTypeCase.familyType, true};
        addFunctionCaseWithPrograms(smokeTests.get(), testName.c_str(), checkQueueFamilyTypeImageSupport,
                                    initQueueFamilyTypePrograms, ignoreQueueFamilyTypeImage, params);
    }

    addNonGraphicsSmokeTests(smokeTests.get(), type);

    return smokeTests.release();
}

} // namespace vkt::synchronization
