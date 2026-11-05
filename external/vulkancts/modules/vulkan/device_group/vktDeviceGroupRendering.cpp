/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2017 The Khronos Group Inc.
 * Copyright (c) 2017 Nvidia Corporation
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *        http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 *//*!
* \file
* \brief Device Group Tests
*//*--------------------------------------------------------------------*/

#include "vktDeviceGroupTests.hpp"
#include "vktCustomInstancesDevices.hpp"

#include "vkDefs.hpp"
#include "vkDeviceUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkMemUtil.hpp"
#include "vkPlatform.hpp"
#include "vkPrograms.hpp"
#include "vkQueryUtil.hpp"
#include "vkRef.hpp"
#include "vkRefUtil.hpp"
#include "vkStrUtil.hpp"
#include "vkTypeUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkSafetyCriticalUtil.hpp"
#include "vktTestCase.hpp"
#include "vktTestCaseUtil.hpp"
#include "vktTestGroupUtil.hpp"

#include "tcuDefs.hpp"
#include "tcuFormatUtil.hpp"
#include "tcuImageCompare.hpp"
#include "tcuResource.hpp"
#include "tcuTestCase.hpp"
#include "tcuTestLog.hpp"
#include "tcuCommandLine.hpp"
#include "tcuTextureUtil.hpp"
#include "tcuImageIO.hpp"

#include "rrRenderer.hpp"

#include <sstream>
#include <cstring>

namespace vkt::DeviceGroup
{
namespace
{

using namespace vk;
using de::UniquePtr;
using std::string;
using std::vector;
using tcu::TestLog;

//Device group test modes
enum TestModeType
{
    TEST_MODE_SFR          = 1 << 0, //!< Split frame rendering
    TEST_MODE_AFR          = 1 << 1, //!< Alternate frame rendering
    TEST_MODE_HOSTMEMORY   = 1 << 2, //!< Use host memory for rendertarget
    TEST_MODE_DEDICATED    = 1 << 3, //!< Use dedicated allocations
    TEST_MODE_PEER_FETCH   = 1 << 4, //!< Peer vertex attributes from peer memory
    TEST_MODE_TESSELLATION = 1 << 5, //!< Generate a tessellated sphere instead of triangle
    TEST_MODE_LINEFILL     = 1 << 6, //!< Draw polygon edges as line segments
};

class RefVertexShader : public rr::VertexShader
{
public:
    RefVertexShader(void) : rr::VertexShader(1, 0)
    {
        m_inputs[0].type = rr::GENERICVECTYPE_FLOAT;
    }
    virtual ~RefVertexShader(void)
    {
    }

    void shadeVertices(const rr::VertexAttrib *inputs, rr::VertexPacket *const *packets, const int numPackets) const
    {
        for (int packetNdx = 0; packetNdx < numPackets; ++packetNdx)
        {
            packets[packetNdx]->position =
                rr::readVertexAttribFloat(inputs[0], packets[packetNdx]->instanceNdx, packets[packetNdx]->vertexNdx);
        }
    }
};

class RefFragmentShader : public rr::FragmentShader
{
public:
    RefFragmentShader(void) : rr::FragmentShader(0, 1)
    {
        m_outputs[0].type = rr::GENERICVECTYPE_FLOAT;
    }

    virtual ~RefFragmentShader(void)
    {
    }

    void shadeFragments(rr::FragmentPacket *, const int numPackets, const rr::FragmentShadingContext &context) const
    {
        for (int packetNdx = 0; packetNdx < numPackets; ++packetNdx)
        {
            for (int fragNdx = 0; fragNdx < rr::NUM_FRAGMENTS_PER_PACKET; ++fragNdx)
            {
                rr::writeFragmentOutput(context, packetNdx, fragNdx, 0, tcu::Vec4(1.0f, 1.0f, 0.0f, 1.0f));
            }
        }
    }
};

void renderReferenceTriangle(const tcu::PixelBufferAccess &dst, const tcu::Vec4 (&vertices)[3], const int subpixelBits)
{
    const RefVertexShader vertShader;
    const RefFragmentShader fragShader;
    const rr::Program program(&vertShader, &fragShader);
    const rr::MultisamplePixelBufferAccess colorBuffer = rr::MultisamplePixelBufferAccess::fromSinglesampleAccess(dst);
    const rr::RenderTarget renderTarget(colorBuffer);
    const rr::RenderState renderState((rr::ViewportState(colorBuffer)), subpixelBits);
    const rr::Renderer renderer;
    const rr::VertexAttrib vertexAttribs[] = {
        rr::VertexAttrib(rr::VERTEXATTRIBTYPE_FLOAT, 4, sizeof(tcu::Vec4), 0, vertices[0].getPtr())};
    renderer.draw(rr::DrawCommand(renderState, renderTarget, program, DE_LENGTH_OF_ARRAY(vertexAttribs),
                                  &vertexAttribs[0],
                                  rr::PrimitiveList(rr::PRIMITIVETYPE_TRIANGLES, DE_LENGTH_OF_ARRAY(vertices), 0)));
}

class DeviceGroupTestInstance : public TestInstance
{
public:
    DeviceGroupTestInstance(Context &context, uint32_t mode);
    ~DeviceGroupTestInstance(void);

private:
    void init(void);
    uint32_t getMemoryIndex(uint32_t memoryTypeBits, uint32_t memoryPropertyFlag);
    bool isPeerFetchAllowed(uint32_t memoryTypeIndex, uint32_t firstdeviceID, uint32_t seconddeviceID);
    void submitBufferAndWaitForIdle(const vk::DeviceInterface &vk, VkCommandBuffer cmdBuf, uint32_t deviceMask);
    virtual tcu::TestStatus iterate(void);

    const InstanceWrapper m_instance;
    DeviceWrapper m_deviceGroup;
    uint32_t m_physicalDeviceCount;
    VkQueue m_deviceGroupQueue;
    vector<VkPhysicalDevice> m_physicalDevices;

    uint32_t m_testMode;
    bool m_useHostMemory;
    bool m_useDedicated;
    bool m_usePeerFetch;
    bool m_subsetAllocation;
    bool m_fillModeNonSolid;
    bool m_drawTessellatedSphere;
};

DeviceGroupTestInstance::DeviceGroupTestInstance(Context &context, const uint32_t mode)
    : TestInstance(context)
    , m_instance(createCustomInstanceFromContext(context))
    , m_physicalDeviceCount(0)
    , m_deviceGroupQueue(VK_NULL_HANDLE)
    , m_testMode(mode)
    , m_useHostMemory(m_testMode & TEST_MODE_HOSTMEMORY)
    , m_useDedicated(m_testMode & TEST_MODE_DEDICATED)
    , m_usePeerFetch(m_testMode & TEST_MODE_PEER_FETCH)
    , m_subsetAllocation(true)
    , m_fillModeNonSolid(m_testMode & TEST_MODE_LINEFILL)
    , m_drawTessellatedSphere(m_testMode & TEST_MODE_TESSELLATION)
{
    init();
}

DeviceGroupTestInstance::~DeviceGroupTestInstance()
{
}

uint32_t DeviceGroupTestInstance::getMemoryIndex(const uint32_t memoryTypeBits, const uint32_t memoryPropertyFlag)
{
    const VkPhysicalDeviceMemoryProperties deviceMemProps =
        getPhysicalDeviceMemoryProperties(m_instance.getDriver(), m_deviceGroup.getPhysicalDevice());
    for (uint32_t memoryTypeNdx = 0; memoryTypeNdx < deviceMemProps.memoryTypeCount; memoryTypeNdx++)
    {
        if ((memoryTypeBits & (1u << memoryTypeNdx)) != 0 &&
            (deviceMemProps.memoryTypes[memoryTypeNdx].propertyFlags & memoryPropertyFlag) == memoryPropertyFlag)
            return memoryTypeNdx;
    }
    TCU_THROW(NotSupportedError, "No compatible memory type found");
}

bool DeviceGroupTestInstance::isPeerFetchAllowed(uint32_t memoryTypeIndex, uint32_t firstdeviceID,
                                                 uint32_t seconddeviceID)
{
    VkPeerMemoryFeatureFlags peerMemFeatures1;
    VkPeerMemoryFeatureFlags peerMemFeatures2;
    const DeviceInterface &vk = m_deviceGroup.getDriver();
    const VkPhysicalDeviceMemoryProperties deviceMemProps1 =
        getPhysicalDeviceMemoryProperties(m_instance.getDriver(), m_physicalDevices[firstdeviceID]);
    const VkPhysicalDeviceMemoryProperties deviceMemProps2 =
        getPhysicalDeviceMemoryProperties(m_instance.getDriver(), m_physicalDevices[seconddeviceID]);
    vk.getDeviceGroupPeerMemoryFeatures(*m_deviceGroup, deviceMemProps2.memoryTypes[memoryTypeIndex].heapIndex,
                                        firstdeviceID, seconddeviceID, &peerMemFeatures1);
    vk.getDeviceGroupPeerMemoryFeatures(*m_deviceGroup, deviceMemProps1.memoryTypes[memoryTypeIndex].heapIndex,
                                        seconddeviceID, firstdeviceID, &peerMemFeatures2);
    return (peerMemFeatures1 & VK_PEER_MEMORY_FEATURE_GENERIC_SRC_BIT) &&
           (peerMemFeatures2 & VK_PEER_MEMORY_FEATURE_GENERIC_SRC_BIT);
}

void DeviceGroupTestInstance::init(void)
{
    vector<string> deviceExtensions;

    if (!isCoreDeviceExtension(m_context.getUsedApiVersion(), "VK_KHR_device_group"))
        deviceExtensions.push_back("VK_KHR_device_group");

    if (m_useDedicated)
    {
        if (!isCoreDeviceExtension(m_context.getUsedApiVersion(), "VK_KHR_dedicated_allocation"))
            deviceExtensions.push_back("VK_KHR_dedicated_allocation");
    }

    const InstanceInterface &instanceDriver = m_instance.getDriver();
    const uint32_t queueFamilyIndex         = m_context.getUniversalQueueFamilyIndex();
    const uint32_t queueIndex               = 0;
    const float queuePriority               = 1.0f;
    vector<const char *> extensionPtrs;
    vector<const char *> layerPtrs;
    vector<string> enabledLayers;

    {
        const tcu::CommandLine &cmdLine = m_context.getTestContext().getCommandLine();
        const vector<vk::VkPhysicalDeviceGroupProperties> properties =
            enumeratePhysicalDeviceGroups(instanceDriver, m_instance);
        const int kGroupId    = cmdLine.getVKDeviceGroupId();
        const int kGroupIndex = kGroupId - 1;
        const int kDevId      = cmdLine.getVKDeviceId();
        const int kDevIndex   = kDevId - 1;

        m_physicalDeviceCount = properties[kGroupIndex].physicalDeviceCount;
        for (uint32_t idx = 0; idx < m_physicalDeviceCount; idx++)
        {
            m_physicalDevices.push_back(properties[kGroupIndex].physicalDevices[idx]);
        }

        if (!(m_testMode & TEST_MODE_AFR) || (m_physicalDeviceCount > 1))
        {
            if (!isCoreDeviceExtension(m_context.getUsedApiVersion(), "VK_KHR_bind_memory2"))
                deviceExtensions.push_back("VK_KHR_bind_memory2");
        }

        const VkDeviceQueueCreateInfo deviceQueueCreateInfo{
            VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, //type
            nullptr,                                    //pNext
            (VkDeviceQueueCreateFlags)0u,               //flags
            queueFamilyIndex,                           //queueFamilyIndex;
            1u,                                         //queueCount;
            &queuePriority,                             //pQueuePriorities;
        };
        VkDeviceGroupDeviceCreateInfo deviceGroupInfo{
            VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO, //stype
            nullptr,                                           //pNext
            properties[kGroupIndex].physicalDeviceCount,       //physicalDeviceCount
            properties[kGroupIndex].physicalDevices            //physicalDevices
        };

        VkPhysicalDevice physicalDevice                = properties[kGroupIndex].physicalDevices[kDevIndex];
        VkPhysicalDeviceFeatures enabledDeviceFeatures = getPhysicalDeviceFeatures(instanceDriver, physicalDevice);
        m_subsetAllocation                             = properties[kGroupIndex].subsetAllocation;

        extensionPtrs.resize(deviceExtensions.size());
        for (size_t ndx = 0; ndx < deviceExtensions.size(); ++ndx)
            extensionPtrs[ndx] = deviceExtensions[ndx].c_str();

        const VkDeviceCreateInfo deviceCreateInfo = {
            VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,                  //sType;
            &deviceGroupInfo,                                      //pNext;
            (VkDeviceCreateFlags)0u,                               //flags
            1,                                                     //queueRecordCount;
            &deviceQueueCreateInfo,                                //pRequestedQueues;
            0u,                                                    //layerCount;
            nullptr,                                               //ppEnabledLayerNames;
            (uint32_t)extensionPtrs.size(),                        //extensionCount;
            (extensionPtrs.empty() ? nullptr : &extensionPtrs[0]), //ppEnabledExtensionNames;
            &enabledDeviceFeatures,                                //pEnabledFeatures;
        };
        m_deviceGroup = m_instance.createCustomDevice(physicalDevice, &deviceCreateInfo);
    }

    m_deviceGroupQueue = getDeviceQueue(m_deviceGroup.getDriver(), *m_deviceGroup, queueFamilyIndex, queueIndex);
}

void DeviceGroupTestInstance::submitBufferAndWaitForIdle(const vk::DeviceInterface &vk, VkCommandBuffer cmdBuf,
                                                         uint32_t deviceMask)
{
    submitCommandsAndWait(vk, *m_deviceGroup, m_deviceGroupQueue, cmdBuf, true, deviceMask);
    VK_CHECK(vk.deviceWaitIdle(*m_deviceGroup));
}

tcu::TestStatus DeviceGroupTestInstance::iterate(void)
{
    const InstanceInterface &vki = m_instance.getDriver();
    const DeviceInterface &vk    = m_deviceGroup.getDriver();

    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const tcu::UVec2 renderSize(256, 256);
    const VkFormat colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    const tcu::Vec4 clearColor(0.125f, 0.25f, 0.75f, 1.0f);
    const tcu::Vec4 drawColor(1.0f, 1.0f, 0.0f, 1.0f);
    const float tessLevel            = 16.0f;
    vk::Allocator &memAlloc          = m_deviceGroup.getAllocator();
    bool iterateResultSuccess        = false;
    const tcu::Vec4 sphereVertices[] = {
        tcu::Vec4(0.0f, 0.0f, 1.0f, 1.0f),  tcu::Vec4(0.0f, 1.0f, 0.0f, 1.0f),  tcu::Vec4(1.0f, 0.0f, 0.0f, 1.0f),
        tcu::Vec4(0.0f, 0.0f, -1.0f, 1.0f), tcu::Vec4(0.0f, -1.0f, 0.0f, 1.0f), tcu::Vec4(-1.0f, 0.0f, 0.0f, 1.0f),
    };
    const uint32_t sphereIndices[] = {0, 1, 2, 2, 1, 3, 3, 1, 5, 5, 1, 0, 0, 2, 4, 2, 3, 4, 3, 5, 4, 5, 0, 4};
    const tcu::Vec4 triVertices[]  = {tcu::Vec4(-0.5f, -0.5f, 0.0f, 1.0f), tcu::Vec4(+0.5f, -0.5f, 0.0f, 1.0f),
                                      tcu::Vec4(0.0f, +0.5f, 0.0f, 1.0f)};
    const uint32_t triIndices[]    = {0, 1, 2};
    const tcu::Vec4 *vertices      = m_drawTessellatedSphere ? &sphereVertices[0] : &triVertices[0];
    const uint32_t *indices        = m_drawTessellatedSphere ? &sphereIndices[0] : &triIndices[0];
    const uint32_t verticesSize =
        m_drawTessellatedSphere ? uint32_t(sizeof(sphereVertices)) : uint32_t(sizeof(triVertices));
    const uint32_t numIndices = m_drawTessellatedSphere ? uint32_t(sizeof(sphereIndices) / sizeof(sphereIndices[0])) :
                                                          uint32_t(sizeof(triIndices) / sizeof(triIndices[0]));
    const uint32_t indicesSize =
        m_drawTessellatedSphere ? uint32_t(sizeof(sphereIndices)) : uint32_t(sizeof(triIndices));

    // Loop through all physical devices in the device group
    for (uint32_t physDevID = 0; physDevID < m_physicalDeviceCount; physDevID++)
    {
        const uint32_t firstDeviceID  = physDevID;
        const uint32_t secondDeviceID = (firstDeviceID + 1) % m_physicalDeviceCount;
        vector<uint32_t> deviceIndices(m_physicalDeviceCount);
        bool isPeerMemAsCopySrcAllowed = true;
        // Set broadcast on memory allocation
        const uint32_t allocDeviceMask =
            m_subsetAllocation ? (1 << firstDeviceID) | (1 << secondDeviceID) : (1 << m_physicalDeviceCount) - 1;

        for (uint32_t i = 0; i < m_physicalDeviceCount; i++)
            deviceIndices[i] = i;
        deviceIndices[firstDeviceID]  = secondDeviceID;
        deviceIndices[secondDeviceID] = firstDeviceID;

        VkMemoryRequirements memReqs = {
            0, // VkDeviceSize        size
            0, // VkDeviceSize        alignment
            0, // uint32_t            memoryTypeBits
        };
        uint32_t memoryTypeNdx = 0;
        de::MovePtr<Allocation> stagingVertexBufferMemory;
        de::MovePtr<Allocation> stagingIndexBufferMemory;
        de::MovePtr<Allocation> stagingUniformBufferMemory;
        de::MovePtr<Allocation> stagingSboBufferMemory;

        vk::Move<vk::VkDeviceMemory> vertexBufferMemory;
        vk::Move<vk::VkDeviceMemory> indexBufferMemory;
        vk::Move<vk::VkDeviceMemory> uniformBufferMemory;
        vk::Move<vk::VkDeviceMemory> sboBufferMemory;
        vk::Move<vk::VkDeviceMemory> renderImageMemory;
        vk::Move<vk::VkDeviceMemory> readImageMemory;

        Move<VkRenderPass> renderPass;
        Move<VkImage> renderImage;
        Move<VkImage> readImage;

        Move<VkDescriptorSetLayout> descriptorSetLayout;
        Move<VkDescriptorPool> descriptorPool;
        Move<VkDescriptorSet> descriptorSet;

        Move<VkBuffer> stagingVertexBuffer;
        Move<VkBuffer> stagingUniformBuffer;
        Move<VkBuffer> stagingIndexBuffer;
        Move<VkBuffer> stagingSboBuffer;

        Move<VkBuffer> vertexBuffer;
        Move<VkBuffer> indexBuffer;
        Move<VkBuffer> uniformBuffer;
        Move<VkBuffer> sboBuffer;

        Move<VkPipeline> pipeline;
        Move<VkPipelineLayout> pipelineLayout;

        Move<VkImageView> colorAttView;
        Move<VkFramebuffer> framebuffer;
        Move<VkCommandPool> cmdPool;
        Move<VkCommandBuffer> cmdBuffer;

        VkMemoryDedicatedAllocateInfo dedicatedAllocInfo = {
            VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, // sType
            nullptr,                                          // pNext
            VK_NULL_HANDLE,                                   // image
            VK_NULL_HANDLE                                    // buffer
        };

        VkMemoryAllocateFlagsInfo allocDeviceMaskInfo = {
            VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,   // sType
            m_useDedicated ? &dedicatedAllocInfo : nullptr, // pNext
            VK_MEMORY_ALLOCATE_DEVICE_MASK_BIT,             // flags
            allocDeviceMask,                                // deviceMask
        };

        VkMemoryAllocateInfo allocInfo = {
            VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, // sType
            &allocDeviceMaskInfo,                   // pNext
            0u,                                     // allocationSize
            0u,                                     // memoryTypeIndex
        };

        // create vertex buffers
        {
            const VkBufferCreateInfo stagingVertexBufferParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // sType
                nullptr,                              // pNext
                0u,                                   // flags
                (VkDeviceSize)verticesSize,           // size
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,     // usage
                VK_SHARING_MODE_EXCLUSIVE,            // sharingMode
                1u,                                   // queueFamilyIndexCount
                &queueFamilyIndex,                    // pQueueFamilyIndices
            };
            stagingVertexBuffer       = createBuffer(vk, *m_deviceGroup, &stagingVertexBufferParams);
            stagingVertexBufferMemory = memAlloc.allocate(
                getBufferMemoryRequirements(vk, *m_deviceGroup, *stagingVertexBuffer), MemoryRequirement::HostVisible);
            VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, *stagingVertexBuffer, stagingVertexBufferMemory->getMemory(),
                                         stagingVertexBufferMemory->getOffset()));

            void *vertexBufPtr = stagingVertexBufferMemory->getHostPtr();
            std::memcpy(vertexBufPtr, &vertices[0], verticesSize);
            flushAlloc(vk, *m_deviceGroup, *stagingVertexBufferMemory);
        }

        {
            const VkBufferCreateInfo vertexBufferParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,                                 // sType
                nullptr,                                                              // pNext
                0u,                                                                   // flags
                (VkDeviceSize)verticesSize,                                           // size
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, // usage
                VK_SHARING_MODE_EXCLUSIVE,                                            // sharingMode
                1u,                                                                   // queueFamilyIndexCount
                &queueFamilyIndex,                                                    // pQueueFamilyIndices
            };
            vertexBuffer = createBuffer(vk, *m_deviceGroup, &vertexBufferParams);

            memReqs       = getBufferMemoryRequirements(vk, *m_deviceGroup, vertexBuffer.get());
            memoryTypeNdx = getMemoryIndex(memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

            dedicatedAllocInfo.buffer = vertexBuffer.get();
            allocInfo.allocationSize  = memReqs.size;
            allocInfo.memoryTypeIndex = memoryTypeNdx;
            vertexBufferMemory        = allocateMemory(vk, *m_deviceGroup, &allocInfo);

            if (m_usePeerFetch && !isPeerFetchAllowed(memoryTypeNdx, firstDeviceID, secondDeviceID))
                TCU_THROW(NotSupportedError, "Peer fetch is not supported.");

            // Bind vertex buffer
            if (m_usePeerFetch)
            {
                VkBindBufferMemoryDeviceGroupInfo devGroupBindInfo = {
                    VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_DEVICE_GROUP_INFO, // sType
                    nullptr,                                                // pNext
                    m_physicalDeviceCount,                                  // deviceIndexCount
                    &deviceIndices[0],                                      // pDeviceIndices
                };

                VkBindBufferMemoryInfo bindInfo = {
                    VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, // sType
                    &devGroupBindInfo,                         // pNext
                    vertexBuffer.get(),                        // buffer
                    vertexBufferMemory.get(),                  // memory
                    0u,                                        // memoryOffset
                };
                VK_CHECK(vk.bindBufferMemory2(*m_deviceGroup, 1, &bindInfo));
            }
            else
                VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, *vertexBuffer, vertexBufferMemory.get(), 0));
        }

        // create index buffers
        {
            const VkBufferCreateInfo stagingIndexBufferParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // sType
                nullptr,                              // pNext
                0u,                                   // flags
                (VkDeviceSize)indicesSize,            // size
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,     // usage
                VK_SHARING_MODE_EXCLUSIVE,            // sharingMode
                1u,                                   // queueFamilyIndexCount
                &queueFamilyIndex,                    // pQueueFamilyIndices
            };
            stagingIndexBuffer       = createBuffer(vk, *m_deviceGroup, &stagingIndexBufferParams);
            stagingIndexBufferMemory = memAlloc.allocate(
                getBufferMemoryRequirements(vk, *m_deviceGroup, *stagingIndexBuffer), MemoryRequirement::HostVisible);
            VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, *stagingIndexBuffer, stagingIndexBufferMemory->getMemory(),
                                         stagingIndexBufferMemory->getOffset()));

            void *indexBufPtr = stagingIndexBufferMemory->getHostPtr();
            std::memcpy(indexBufPtr, &indices[0], indicesSize);
            flushAlloc(vk, *m_deviceGroup, *stagingIndexBufferMemory);
        }

        {
            const VkBufferCreateInfo indexBufferParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,                                // sType
                nullptr,                                                             // pNext
                0u,                                                                  // flags
                (VkDeviceSize)indicesSize,                                           // size
                VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, // usage
                VK_SHARING_MODE_EXCLUSIVE,                                           // sharingMode
                1u,                                                                  // queueFamilyIndexCount
                &queueFamilyIndex,                                                   // pQueueFamilyIndices
            };
            indexBuffer = createBuffer(vk, *m_deviceGroup, &indexBufferParams);

            memReqs       = getBufferMemoryRequirements(vk, *m_deviceGroup, indexBuffer.get());
            memoryTypeNdx = getMemoryIndex(memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

            dedicatedAllocInfo.buffer = indexBuffer.get();
            allocInfo.allocationSize  = memReqs.size;
            allocInfo.memoryTypeIndex = memoryTypeNdx;
            indexBufferMemory         = allocateMemory(vk, *m_deviceGroup, &allocInfo);

            if (m_usePeerFetch && !isPeerFetchAllowed(memoryTypeNdx, firstDeviceID, secondDeviceID))
                TCU_THROW(NotSupportedError, "Peer fetch is not supported.");

            // Bind index buffer
            if (m_usePeerFetch)
            {
                VkBindBufferMemoryDeviceGroupInfo devGroupBindInfo = {
                    VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_DEVICE_GROUP_INFO, // sType
                    nullptr,                                                // pNext
                    m_physicalDeviceCount,                                  // deviceIndexCount
                    &deviceIndices[0],                                      // pDeviceIndices
                };

                VkBindBufferMemoryInfo bindInfo = {
                    VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, // sType
                    &devGroupBindInfo,                         // pNext
                    indexBuffer.get(),                         // buffer
                    indexBufferMemory.get(),                   // memory
                    0u,                                        // memoryOffset
                };
                VK_CHECK(vk.bindBufferMemory2(*m_deviceGroup, 1, &bindInfo));
            }
            else
                VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, *indexBuffer, indexBufferMemory.get(), 0));
        }

        // create uniform buffers
        {
            const VkBufferCreateInfo stagingUniformBufferParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // sType
                nullptr,                              // pNext
                0u,                                   // flags
                (VkDeviceSize)sizeof(drawColor),      // size
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,     // usage
                VK_SHARING_MODE_EXCLUSIVE,            // sharingMode
                1u,                                   // queueFamilyIndexCount
                &queueFamilyIndex,                    // pQueueFamilyIndices
            };
            stagingUniformBuffer       = createBuffer(vk, *m_deviceGroup, &stagingUniformBufferParams);
            stagingUniformBufferMemory = memAlloc.allocate(
                getBufferMemoryRequirements(vk, *m_deviceGroup, *stagingUniformBuffer), MemoryRequirement::HostVisible);
            VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, *stagingUniformBuffer, stagingUniformBufferMemory->getMemory(),
                                         stagingUniformBufferMemory->getOffset()));

            void *uniformBufPtr = stagingUniformBufferMemory->getHostPtr();
            std::memcpy(uniformBufPtr, &drawColor[0], sizeof(drawColor));
            flushAlloc(vk, *m_deviceGroup, *stagingUniformBufferMemory);
        }

        {
            const VkBufferCreateInfo uniformBufferParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,                                  // sType
                nullptr,                                                               // pNext
                0u,                                                                    // flags
                (VkDeviceSize)sizeof(drawColor),                                       // size
                VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, // usage
                VK_SHARING_MODE_EXCLUSIVE,                                             // sharingMode
                1u,                                                                    // queueFamilyIndexCount
                &queueFamilyIndex,                                                     // pQueueFamilyIndices
            };
            uniformBuffer = createBuffer(vk, *m_deviceGroup, &uniformBufferParams);

            memReqs       = getBufferMemoryRequirements(vk, *m_deviceGroup, uniformBuffer.get());
            memoryTypeNdx = getMemoryIndex(memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

            dedicatedAllocInfo.buffer = uniformBuffer.get();
            allocInfo.allocationSize  = memReqs.size;
            allocInfo.memoryTypeIndex = memoryTypeNdx;
            uniformBufferMemory       = allocateMemory(vk, *m_deviceGroup, &allocInfo);

            if (m_usePeerFetch && !isPeerFetchAllowed(memoryTypeNdx, firstDeviceID, secondDeviceID))
                TCU_THROW(NotSupportedError, "Peer fetch is not supported.");

            if (m_usePeerFetch)
            {
                VkBindBufferMemoryDeviceGroupInfo devGroupBindInfo = {
                    VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_DEVICE_GROUP_INFO, // sType
                    nullptr,                                                // pNext
                    m_physicalDeviceCount,                                  // deviceIndexCount
                    &deviceIndices[0],                                      // pDeviceIndices
                };

                VkBindBufferMemoryInfo bindInfo = {
                    VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, // sType
                    &devGroupBindInfo,                         // pNext
                    uniformBuffer.get(),                       // buffer
                    uniformBufferMemory.get(),                 // memory
                    0u,                                        // memoryOffset
                };
                VK_CHECK(vk.bindBufferMemory2(*m_deviceGroup, 1, &bindInfo));
            }
            else
                VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, uniformBuffer.get(), uniformBufferMemory.get(), 0));
        }

        // create SBO buffers
        {
            const VkBufferCreateInfo stagingSboBufferParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // sType
                nullptr,                              // pNext
                0u,                                   // flags
                (VkDeviceSize)sizeof(tessLevel),      // size
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,     // usage
                VK_SHARING_MODE_EXCLUSIVE,            // sharingMode
                1u,                                   // queueFamilyIndexCount
                &queueFamilyIndex,                    // pQueueFamilyIndices
            };
            stagingSboBuffer       = createBuffer(vk, *m_deviceGroup, &stagingSboBufferParams);
            stagingSboBufferMemory = memAlloc.allocate(
                getBufferMemoryRequirements(vk, *m_deviceGroup, *stagingSboBuffer), MemoryRequirement::HostVisible);
            VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, *stagingSboBuffer, stagingSboBufferMemory->getMemory(),
                                         stagingSboBufferMemory->getOffset()));

            void *sboBufPtr = stagingSboBufferMemory->getHostPtr();
            std::memcpy(sboBufPtr, &tessLevel, sizeof(tessLevel));
            flushAlloc(vk, *m_deviceGroup, *stagingSboBufferMemory);
        }

        {
            const VkBufferCreateInfo sboBufferParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,                                  // sType
                nullptr,                                                               // pNext
                0u,                                                                    // flags
                (VkDeviceSize)sizeof(tessLevel),                                       // size
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, // usage
                VK_SHARING_MODE_EXCLUSIVE,                                             // sharingMode
                1u,                                                                    // queueFamilyIndexCount
                &queueFamilyIndex,                                                     // pQueueFamilyIndices
            };
            sboBuffer = createBuffer(vk, *m_deviceGroup, &sboBufferParams);

            memReqs       = getBufferMemoryRequirements(vk, *m_deviceGroup, sboBuffer.get());
            memoryTypeNdx = getMemoryIndex(memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

            dedicatedAllocInfo.buffer = sboBuffer.get();
            allocInfo.allocationSize  = memReqs.size;
            allocInfo.memoryTypeIndex = memoryTypeNdx;
            sboBufferMemory           = allocateMemory(vk, *m_deviceGroup, &allocInfo);

            if (m_usePeerFetch && !isPeerFetchAllowed(memoryTypeNdx, firstDeviceID, secondDeviceID))
                TCU_THROW(NotSupportedError, "Peer fetch is not supported.");

            if (m_usePeerFetch)
            {
                VkBindBufferMemoryDeviceGroupInfo devGroupBindInfo = {
                    VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_DEVICE_GROUP_INFO, // sType
                    nullptr,                                                // pNext
                    m_physicalDeviceCount,                                  // deviceIndexCount
                    &deviceIndices[0],                                      // pDeviceIndices
                };

                VkBindBufferMemoryInfo bindInfo = {
                    VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, // sType
                    &devGroupBindInfo,                         // pNext
                    sboBuffer.get(),                           // buffer
                    sboBufferMemory.get(),                     // memory
                    0u,                                        // memoryOffset
                };
                VK_CHECK(vk.bindBufferMemory2(*m_deviceGroup, 1, &bindInfo));
            }
            else
                VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, sboBuffer.get(), sboBufferMemory.get(), 0));
        }

        // Create image resources
        // Use a consistent usage flag because of memory aliasing
        VkImageUsageFlags imageUsageFlag =
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        {
            // Check for SFR support
            VkImageFormatProperties properties;
            if ((m_testMode & TEST_MODE_SFR) &&
                vki.getPhysicalDeviceImageFormatProperties(m_deviceGroup.getPhysicalDevice(),
                                                           colorFormat,             // format
                                                           VK_IMAGE_TYPE_2D,        // type
                                                           VK_IMAGE_TILING_OPTIMAL, // tiling
                                                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                                               VK_IMAGE_USAGE_TRANSFER_SRC_BIT,             // usage
                                                           VK_IMAGE_CREATE_SPLIT_INSTANCE_BIND_REGIONS_BIT, // flags
                                                           &properties) != VK_SUCCESS) // properties
            {
                TCU_THROW(NotSupportedError, "Format not supported for SFR");
            }

            VkImageCreateFlags imageCreateFlags = VK_IMAGE_CREATE_ALIAS_BIT; // The image objects alias same memory
            if ((m_testMode & TEST_MODE_SFR) && (m_physicalDeviceCount > 1))
            {
                imageCreateFlags |= VK_IMAGE_CREATE_SPLIT_INSTANCE_BIND_REGIONS_BIT;
            }

            const VkImageCreateInfo imageParams = {
                VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // sType
                nullptr,                             // pNext
                imageCreateFlags,                    // flags
                VK_IMAGE_TYPE_2D,                    // imageType
                colorFormat,                         // format
                {renderSize.x(), renderSize.y(), 1}, // extent
                1u,                                  // mipLevels
                1u,                                  // arraySize
                VK_SAMPLE_COUNT_1_BIT,               // samples
                VK_IMAGE_TILING_OPTIMAL,             // tiling
                imageUsageFlag,                      // usage
                VK_SHARING_MODE_EXCLUSIVE,           // sharingMode
                1u,                                  // queueFamilyIndexCount
                &queueFamilyIndex,                   // pQueueFamilyIndices
                VK_IMAGE_LAYOUT_UNDEFINED,           // initialLayout
            };

            renderImage = createImage(vk, *m_deviceGroup, &imageParams);
            readImage   = createImage(vk, *m_deviceGroup, &imageParams);

            dedicatedAllocInfo.image  = *renderImage;
            dedicatedAllocInfo.buffer = VK_NULL_HANDLE;
            memReqs                   = getImageMemoryRequirements(vk, *m_deviceGroup, renderImage.get());
            memoryTypeNdx =
                getMemoryIndex(memReqs.memoryTypeBits, m_useHostMemory ? 0 : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            allocInfo.allocationSize  = memReqs.size;
            allocInfo.memoryTypeIndex = memoryTypeNdx;
            renderImageMemory         = allocateMemory(vk, *m_deviceGroup, &allocInfo);

            dedicatedAllocInfo.image  = *readImage;
            dedicatedAllocInfo.buffer = VK_NULL_HANDLE;
            memReqs                   = getImageMemoryRequirements(vk, *m_deviceGroup, readImage.get());
            memoryTypeNdx =
                getMemoryIndex(memReqs.memoryTypeBits, m_useHostMemory ? 0 : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            allocInfo.allocationSize  = memReqs.size;
            allocInfo.memoryTypeIndex = memoryTypeNdx;
            readImageMemory           = allocateMemory(vk, *m_deviceGroup, &allocInfo);
        }

        VK_CHECK(vk.bindImageMemory(*m_deviceGroup, *renderImage, renderImageMemory.get(), 0));
        VK_CHECK(vk.bindImageMemory(*m_deviceGroup, *readImage, readImageMemory.get(), 0));

        // Create renderpass
        {
            const VkAttachmentDescription colorAttachmentDescription = {
                (VkAttachmentDescriptionFlags)0,          // VkAttachmentDescriptionFlags    flags
                colorFormat,                              // VkFormat                        format
                VK_SAMPLE_COUNT_1_BIT,                    // VkSampleCountFlagBits           samples
                VK_ATTACHMENT_LOAD_OP_CLEAR,              // VkAttachmentLoadOp              loadOp
                VK_ATTACHMENT_STORE_OP_STORE,             // VkAttachmentStoreOp             storeOp
                VK_ATTACHMENT_LOAD_OP_DONT_CARE,          // VkAttachmentLoadOp              stencilLoadOp
                VK_ATTACHMENT_STORE_OP_DONT_CARE,         // VkAttachmentStoreOp             stencilStoreOp
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout                   initialLayout
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout                   finalLayout
            };

            const VkAttachmentReference colorAttachmentRef = {
                0u,                                      // uint32_t         attachment
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL // VkImageLayout    layout
            };

            const VkSubpassDescription subpassDescription = {
                (VkSubpassDescriptionFlags)0,    // VkSubpassDescriptionFlags       flags
                VK_PIPELINE_BIND_POINT_GRAPHICS, // VkPipelineBindPoint             pipelineBindPoint
                0u,                              // uint32_t                        inputAttachmentCount
                nullptr,                         // const VkAttachmentReference*    pInputAttachments
                1u,                              // uint32_t                        colorAttachmentCount
                &colorAttachmentRef,             // const VkAttachmentReference*    pColorAttachments
                nullptr,                         // const VkAttachmentReference*    pResolveAttachments
                nullptr,                         // const VkAttachmentReference*    pDepthStencilAttachment
                0u,                              // uint32_t                        preserveAttachmentCount
                nullptr                          // const uint32_t*                 pPreserveAttachments
            };

            const VkRenderPassCreateInfo renderPassInfo = {
                VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, // VkStructureType                   sType
                nullptr,                                   // const void*                       pNext
                (VkRenderPassCreateFlags)0,                // VkRenderPassCreateFlags           flags
                1,                                         // uint32_t                          attachmentCount
                &colorAttachmentDescription,               // const VkAttachmentDescription*    pAttachments
                1u,                                        // uint32_t                          subpassCount
                &subpassDescription,                       // const VkSubpassDescription*       pSubpasses
                0u,                                        // uint32_t                          dependencyCount
                nullptr                                    // const VkSubpassDependency*        pDependencies
            };

            renderPass = createRenderPass(vk, *m_deviceGroup, &renderPassInfo, nullptr);
        }

        // Create descriptors
        {
            vector<VkDescriptorSetLayoutBinding> layoutBindings;
            vector<VkDescriptorPoolSize> descriptorTypes;
            vector<VkWriteDescriptorSet> writeDescritporSets;

            const VkDescriptorSetLayoutBinding layoutBindingUBO = {
                0u,                                // uint32_t binding;
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // VkDescriptorType descriptorType;
                1u,                                // uint32_t descriptorCount;
                VK_SHADER_STAGE_FRAGMENT_BIT,      // VkShaderStageFlags stageFlags;
                nullptr                            // const VkSampler* pImmutableSamplers;
            };
            const VkDescriptorSetLayoutBinding layoutBindingSBO = {
                1u,                                       // uint32_t binding;
                VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,        // VkDescriptorType descriptorType;
                1u,                                       // uint32_t descriptorCount;
                VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, // VkShaderStageFlags stageFlags;
                nullptr                                   // const VkSampler* pImmutableSamplers;
            };

            layoutBindings.push_back(layoutBindingUBO);
            if (m_drawTessellatedSphere)
                layoutBindings.push_back(layoutBindingSBO);

            const VkDescriptorSetLayoutCreateInfo descriptorLayoutParams = {
                VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, // VkStructureType sType;
                nullptr,                                             // cost void* pNext;
                (VkDescriptorSetLayoutCreateFlags)0,                 // VkDescriptorSetLayoutCreateFlags        flags
                uint32_t(layoutBindings.size()),                     // uint32_t count;
                layoutBindings.data()                                // const VkDescriptorSetLayoutBinding pBinding;
            };
            descriptorSetLayout = createDescriptorSetLayout(vk, *m_deviceGroup, &descriptorLayoutParams);

            const VkDescriptorPoolSize descriptorTypeUBO = {
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, // VkDescriptorType type;
                1                                  // uint32_t count;
            };
            const VkDescriptorPoolSize descriptorTypeSBO = {
                VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, // VkDescriptorType type;
                1                                  // uint32_t count;
            };
            descriptorTypes.push_back(descriptorTypeUBO);
            if (m_drawTessellatedSphere)
                descriptorTypes.push_back(descriptorTypeSBO);

            const VkDescriptorPoolCreateInfo descriptorPoolParams = {
                VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,     // VkStructureType sType;
                nullptr,                                           // void* pNext;
                VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, // VkDescriptorPoolCreateFlags flags;
                1u,                                                // uint32_t maxSets;
                uint32_t(descriptorTypes.size()),                  // uint32_t count;
                descriptorTypes.data()                             // const VkDescriptorTypeCount*        pTypeCount
            };
            descriptorPool = createDescriptorPool(vk, *m_deviceGroup, &descriptorPoolParams);

            const VkDescriptorSetAllocateInfo descriptorSetParams = {
                VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                nullptr,
                *descriptorPool,
                1u,
                &descriptorSetLayout.get(),
            };
            descriptorSet = allocateDescriptorSet(vk, *m_deviceGroup, &descriptorSetParams);

            const VkDescriptorBufferInfo uboDescriptorInfo = {uniformBuffer.get(), 0, (VkDeviceSize)sizeof(drawColor)};
            const VkDescriptorBufferInfo sboDescriptorInfo = {sboBuffer.get(), 0, (VkDeviceSize)sizeof(tessLevel)};
            const VkWriteDescriptorSet writeDescritporSetUBO = {
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, // VkStructureType sType;
                nullptr,                                // const void* pNext;
                *descriptorSet,                         // VkDescriptorSet destSet;
                0,                                      // uint32_t destBinding;
                0,                                      // uint32_t destArrayElement;
                1u,                                     // uint32_t count;
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,      // VkDescriptorType descriptorType;
                nullptr,                                // VkDescriptorImageInfo* pImageInfo;
                &uboDescriptorInfo,                     // VkDescriptorBufferInfo* pBufferInfo;
                nullptr                                 // VkBufferView* pTexelBufferView;
            };

            const VkWriteDescriptorSet writeDescritporSetSBO = {
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, // VkStructureType sType;
                nullptr,                                // const void* pNext;
                *descriptorSet,                         // VkDescriptorSet destSet;
                1,                                      // uint32_t destBinding;
                0,                                      // uint32_t destArrayElement;
                1u,                                     // uint32_t count;
                VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,      // VkDescriptorType descriptorType;
                nullptr,                                // VkDescriptorImageInfo* pImageInfo;
                &sboDescriptorInfo,                     // VkDescriptorBufferInfo* pBufferInfo;
                nullptr                                 // VkBufferView* pTexelBufferView;
            };
            writeDescritporSets.push_back(writeDescritporSetUBO);
            if (m_drawTessellatedSphere)
                writeDescritporSets.push_back(writeDescritporSetSBO);

            vk.updateDescriptorSets(*m_deviceGroup, uint32_t(writeDescritporSets.size()), writeDescritporSets.data(),
                                    0u, nullptr);
        }

        // Create Pipeline
        {
            Move<VkShaderModule> vertShaderModule;
            Move<VkShaderModule> tcssShaderModule;
            Move<VkShaderModule> tessShaderModule;
            Move<VkShaderModule> fragShaderModule;

            const VkDescriptorSetLayout descset                   = descriptorSetLayout.get();
            const VkPipelineLayoutCreateInfo pipelineLayoutParams = {
                VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, // sType
                nullptr,                                       // pNext
                (vk::VkPipelineLayoutCreateFlags)0,            // flags
                1u,                                            // setLayoutCount
                &descset,                                      // pSetLayouts
                0u,                                            // pushConstantRangeCount
                nullptr,                                       // pPushConstantRanges
            };
            pipelineLayout = createPipelineLayout(vk, *m_deviceGroup, &pipelineLayoutParams);

            // Shaders
            vertShaderModule = createShaderModule(vk, *m_deviceGroup, m_context.getBinaryCollection().get("vert"), 0);
            fragShaderModule = createShaderModule(vk, *m_deviceGroup, m_context.getBinaryCollection().get("frag"), 0);

            if (m_drawTessellatedSphere)
            {
                tcssShaderModule =
                    createShaderModule(vk, *m_deviceGroup, m_context.getBinaryCollection().get("tesc"), 0);
                tessShaderModule =
                    createShaderModule(vk, *m_deviceGroup, m_context.getBinaryCollection().get("tese"), 0);
            }

            const std::vector<VkViewport> viewports(1, makeViewport(renderSize));
            const std::vector<VkRect2D> scissors(1, makeRect2D(renderSize));

            const VkPipelineRasterizationStateCreateInfo rasterParams = {
                VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,       // sType
                nullptr,                                                          // pNext
                0u,                                                               // flags
                VK_FALSE,                                                         // depthClampEnable
                VK_FALSE,                                                         // rasterizerDiscardEnable
                m_fillModeNonSolid ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL, // polygonMode
                VK_CULL_MODE_NONE,                                                // cullMode
                VK_FRONT_FACE_COUNTER_CLOCKWISE,                                  // frontFace
                VK_FALSE,                                                         // depthBiasEnable
                0.0f,                                                             // depthBiasConstantFactor
                0.0f,                                                             // depthBiasClamp
                0.0f,                                                             // depthBiasSlopeFactor
                1.0f,                                                             // lineWidth
            };

            const VkPrimitiveTopology topology =
                m_drawTessellatedSphere ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

            pipeline = makeGraphicsPipeline(
                vk,                // const DeviceInterface&                        vk
                *m_deviceGroup,    // const VkDevice                                device
                *pipelineLayout,   // const VkPipelineLayout                        pipelineLayout
                *vertShaderModule, // const VkShaderModule                          vertexShaderModule
                m_drawTessellatedSphere ?
                    *tcssShaderModule :
                    VK_NULL_HANDLE, // const VkShaderModule                          tessellationControlModule,
                m_drawTessellatedSphere ?
                    *tessShaderModule :
                    VK_NULL_HANDLE, // const VkShaderModule                          tessellationEvalModule,
                VK_NULL_HANDLE,     // const VkShaderModule                          geometryShaderModule
                *fragShaderModule,  // const VkShaderModule                          fragmentShaderModule
                *renderPass,        // const VkRenderPass                            renderPass
                viewports,          // const std::vector<VkViewport>&                viewports
                scissors,           // const std::vector<VkRect2D>&                  scissors
                topology,           // const VkPrimitiveTopology                     topology
                0u,                 // const uint32_t                                subpass
                3u,                 // const uint32_t                                patchControlPoints
                nullptr,            // const VkPipelineVertexInputStateCreateInfo*   vertexInputStateCreateInfo
                &rasterParams);     // const VkPipelineRasterizationStateCreateInfo* rasterizationStateCreateInfo
        }

        // Create Framebuffer
        {
            const VkImageViewCreateInfo colorAttViewParams = {
                VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, // sType
                nullptr,                                  // pNext
                0u,                                       // flags
                *renderImage,                             // image
                VK_IMAGE_VIEW_TYPE_2D,                    // viewType
                colorFormat,                              // format
                {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_B,
                 VK_COMPONENT_SWIZZLE_A}, // components
                {
                    VK_IMAGE_ASPECT_COLOR_BIT, // aspectMask
                    0u,                        // baseMipLevel
                    1u,                        // levelCount
                    0u,                        // baseArrayLayer
                    1u,                        // layerCount
                },                             // subresourceRange
            };
            colorAttView = createImageView(vk, *m_deviceGroup, &colorAttViewParams);

            const VkFramebufferCreateInfo framebufferParams = {
                VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, // sType
                nullptr,                                   // pNext
                0u,                                        // flags
                *renderPass,                               // renderPass
                1u,                                        // attachmentCount
                &*colorAttView,                            // pAttachments
                renderSize.x(),                            // width
                renderSize.y(),                            // height
                1u,                                        // layers
            };
            framebuffer = createFramebuffer(vk, *m_deviceGroup, &framebufferParams);
        }

        // Create Command buffer
        {
            const VkCommandPoolCreateInfo cmdPoolParams = {
                VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,      // sType
                nullptr,                                         // pNext
                VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, // flags
                queueFamilyIndex,                                // queueFamilyIndex
            };
            cmdPool = createCommandPool(vk, *m_deviceGroup, &cmdPoolParams);

            const VkCommandBufferAllocateInfo cmdBufParams = {
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, // sType
                nullptr,                                        // pNext
                *cmdPool,                                       // pool
                VK_COMMAND_BUFFER_LEVEL_PRIMARY,                // level
                1u,                                             // bufferCount
            };
            cmdBuffer = allocateCommandBuffer(vk, *m_deviceGroup, &cmdBufParams);
        }

        // Do a layout transition for renderImage
        {
            beginCommandBuffer(vk, *cmdBuffer);
            const VkImageMemoryBarrier colorAttBarrier = {
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,                                       // sType
                nullptr,                                                                      // pNext
                0u,                                                                           // srcAccessMask
                (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT), // dstAccessMask
                VK_IMAGE_LAYOUT_UNDEFINED,                                                    // oldLayout
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,                                     // newLayout
                queueFamilyIndex,                                                             // srcQueueFamilyIndex
                queueFamilyIndex,                                                             // dstQueueFamilyIndex
                *renderImage,                                                                 // image
                {
                    VK_IMAGE_ASPECT_COLOR_BIT, // aspectMask
                    0u,                        // baseMipLevel
                    1u,                        // levelCount
                    0u,                        // baseArrayLayer
                    1u,                        // layerCount
                }                              // subresourceRange
            };
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, (VkDependencyFlags)0, 0, nullptr, 0,
                                  nullptr, 1, &colorAttBarrier);

            endCommandBuffer(vk, *cmdBuffer);
            const uint32_t deviceMask = (1 << firstDeviceID) | (1 << secondDeviceID);
            submitBufferAndWaitForIdle(vk, cmdBuffer.get(), deviceMask);
            m_context.resetCommandPoolForVKSC(*m_deviceGroup, *cmdPool);
        }

        // Bind renderImage across devices for SFR
        if ((m_testMode & TEST_MODE_SFR) && (m_physicalDeviceCount > 1))
        {
            if (m_usePeerFetch && !isPeerFetchAllowed(memoryTypeNdx, firstDeviceID, secondDeviceID))
                TCU_THROW(NotSupportedError, "Peer texture reads is not supported.");

            // Check if peer memory can be used as source of a copy command in case of SFR bindings, always allowed in case of 1 device
            VkPeerMemoryFeatureFlags peerMemFeatures;
            const VkPhysicalDeviceMemoryProperties deviceMemProps =
                getPhysicalDeviceMemoryProperties(vki, m_physicalDevices[secondDeviceID]);
            vk.getDeviceGroupPeerMemoryFeatures(*m_deviceGroup, deviceMemProps.memoryTypes[memoryTypeNdx].heapIndex,
                                                firstDeviceID, secondDeviceID, &peerMemFeatures);
            isPeerMemAsCopySrcAllowed = (peerMemFeatures & VK_PEER_MEMORY_FEATURE_COPY_SRC_BIT);

            VkRect2D zeroRect = {{
                                     0, //    VkOffset2D.x
                                     0, //    VkOffset2D.x
                                 },
                                 {
                                     0, //    VkExtent2D.x
                                     0, //    VkExtent2D.x
                                 }};
            vector<VkRect2D> sfrRects;
            for (uint32_t i = 0; i < m_physicalDeviceCount * m_physicalDeviceCount; i++)
                sfrRects.push_back(zeroRect);

            if (m_physicalDeviceCount == 1u)
            {
                sfrRects[0].extent.width  = (int32_t)renderSize.x();
                sfrRects[0].extent.height = (int32_t)renderSize.y();
            }
            else
            {
                // Split into 2 vertical halves
                sfrRects[firstDeviceID * m_physicalDeviceCount + firstDeviceID].extent.width =
                    (int32_t)renderSize.x() / 2;
                sfrRects[firstDeviceID * m_physicalDeviceCount + firstDeviceID].extent.height = (int32_t)renderSize.y();
                sfrRects[firstDeviceID * m_physicalDeviceCount + secondDeviceID] =
                    sfrRects[firstDeviceID * m_physicalDeviceCount + firstDeviceID];
                sfrRects[firstDeviceID * m_physicalDeviceCount + secondDeviceID].offset.x = (int32_t)renderSize.x() / 2;
                sfrRects[secondDeviceID * m_physicalDeviceCount + firstDeviceID] =
                    sfrRects[firstDeviceID * m_physicalDeviceCount + firstDeviceID];
                sfrRects[secondDeviceID * m_physicalDeviceCount + secondDeviceID] =
                    sfrRects[firstDeviceID * m_physicalDeviceCount + secondDeviceID];
            }

            VkBindImageMemoryDeviceGroupInfo devGroupBindInfo = {
                VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_DEVICE_GROUP_INFO, // sType
                nullptr,                                               // pNext
                0u,                                                    // deviceIndexCount
                nullptr,                                               // pDeviceIndices
                m_physicalDeviceCount * m_physicalDeviceCount,         // SFRRectCount
                &sfrRects[0],                                          // pSFRRects
            };

            VkBindImageMemoryInfo bindInfo = {
                VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO, // sType
                &devGroupBindInfo,                        // pNext
                *renderImage,                             // image
                renderImageMemory.get(),                  // memory
                0u,                                       // memoryOffset
            };
            VK_CHECK(vk.bindImageMemory2(*m_deviceGroup, 1, &bindInfo));
        }

        // Begin recording
        beginCommandBuffer(vk, *cmdBuffer);

        // Update buffers
        {
            const VkBufferMemoryBarrier stagingVertexBufferUpdateBarrier = {
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType sType;
                nullptr,                                 // const void* pNext;
                VK_ACCESS_HOST_WRITE_BIT,                // VkAccessFlags srcAccessMask;
                VK_ACCESS_TRANSFER_READ_BIT,             // VkAccessFlags dstAccessMask;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t srcQueueFamilyIndex;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t dstQueueFamilyIndex;
                stagingVertexBuffer.get(),               // VkBuffer buffer;
                0u,                                      // VkDeviceSize offset;
                verticesSize                             // VkDeviceSize size;
            };

            const VkBufferMemoryBarrier vertexBufferUpdateBarrier = {
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType sType;
                nullptr,                                 // const void* pNext;
                VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags srcAccessMask;
                VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,     // VkAccessFlags dstAccessMask;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t srcQueueFamilyIndex;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t dstQueueFamilyIndex;
                vertexBuffer.get(),                      // VkBuffer buffer;
                0u,                                      // VkDeviceSize offset;
                verticesSize                             // VkDeviceSize size;
            };

            const VkBufferMemoryBarrier stagingIndexBufferUpdateBarrier = {
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType sType;
                nullptr,                                 // const void* pNext;
                VK_ACCESS_HOST_WRITE_BIT,                // VkAccessFlags srcAccessMask;
                VK_ACCESS_TRANSFER_READ_BIT,             // VkAccessFlags dstAccessMask;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t srcQueueFamilyIndex;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t dstQueueFamilyIndex;
                stagingIndexBuffer.get(),                // VkBuffer buffer;
                0u,                                      // VkDeviceSize offset;
                indicesSize                              // VkDeviceSize size;
            };

            const VkBufferMemoryBarrier indexBufferUpdateBarrier = {
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType sType;
                nullptr,                                 // const void* pNext;
                VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags srcAccessMask;
                VK_ACCESS_INDEX_READ_BIT,                // VkAccessFlags dstAccessMask;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t srcQueueFamilyIndex;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t dstQueueFamilyIndex;
                indexBuffer.get(),                       // VkBuffer buffer;
                0u,                                      // VkDeviceSize offset;
                indicesSize                              // VkDeviceSize size;
            };

            const VkBufferMemoryBarrier stagingUboBufferUpdateBarrier = {
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType sType;
                nullptr,                                 // const void* pNext;
                VK_ACCESS_HOST_WRITE_BIT,                // VkAccessFlags srcAccessMask;
                VK_ACCESS_TRANSFER_READ_BIT,             // VkAccessFlags dstAccessMask;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t srcQueueFamilyIndex;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t dstQueueFamilyIndex;
                stagingUniformBuffer.get(),              // VkBuffer buffer;
                0u,                                      // VkDeviceSize offset;
                indicesSize                              // VkDeviceSize size;
            };

            const VkBufferMemoryBarrier uboUpdateBarrier = {
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType sType;
                nullptr,                                 // const void* pNext;
                VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags srcAccessMask;
                VK_ACCESS_UNIFORM_READ_BIT,              // VkAccessFlags dstAccessMask;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t srcQueueFamilyIndex;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t dstQueueFamilyIndex;
                uniformBuffer.get(),                     // VkBuffer buffer;
                0u,                                      // VkDeviceSize offset;
                sizeof(drawColor)                        // VkDeviceSize size;
            };

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  (VkDependencyFlags)0, 0, nullptr, 1, &stagingVertexBufferUpdateBarrier, 0, nullptr);
            VkBufferCopy vertexBufferCopy = {0u, 0u, verticesSize};
            vk.cmdCopyBuffer(*cmdBuffer, stagingVertexBuffer.get(), vertexBuffer.get(), 1u, &vertexBufferCopy);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                                  (VkDependencyFlags)0, 0, nullptr, 1, &vertexBufferUpdateBarrier, 0, nullptr);

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  (VkDependencyFlags)0, 0, nullptr, 1, &stagingIndexBufferUpdateBarrier, 0, nullptr);
            VkBufferCopy indexBufferCopy = {0u, 0u, indicesSize};
            vk.cmdCopyBuffer(*cmdBuffer, stagingIndexBuffer.get(), indexBuffer.get(), 1u, &indexBufferCopy);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                                  (VkDependencyFlags)0, 0, nullptr, 1, &indexBufferUpdateBarrier, 0, nullptr);

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  (VkDependencyFlags)0, 0, nullptr, 1, &stagingUboBufferUpdateBarrier, 0, nullptr);
            VkBufferCopy uboBufferCopy = {0u, 0u, sizeof(drawColor)};
            vk.cmdCopyBuffer(*cmdBuffer, stagingUniformBuffer.get(), uniformBuffer.get(), 1u, &uboBufferCopy);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                  (VkDependencyFlags)0, 0, nullptr, 1, &uboUpdateBarrier, 0, nullptr);

            if (m_drawTessellatedSphere)
            {
                const VkBufferMemoryBarrier stagingsboUpdateBarrier = {
                    VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType sType;
                    nullptr,                                 // const void* pNext;
                    VK_ACCESS_HOST_WRITE_BIT,                // VkAccessFlags srcAccessMask;
                    VK_ACCESS_TRANSFER_READ_BIT,             // VkAccessFlags dstAccessMask;
                    VK_QUEUE_FAMILY_IGNORED,                 // uint32_t srcQueueFamilyIndex;
                    VK_QUEUE_FAMILY_IGNORED,                 // uint32_t dstQueueFamilyIndex;
                    stagingSboBuffer.get(),                  // VkBuffer buffer;
                    0u,                                      // VkDeviceSize offset;
                    sizeof(tessLevel)                        // VkDeviceSize size;
                };

                const VkBufferMemoryBarrier sboUpdateBarrier = {
                    VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType sType;
                    nullptr,                                 // const void* pNext;
                    VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags srcAccessMask;
                    VK_ACCESS_SHADER_READ_BIT,               // VkAccessFlags dstAccessMask;
                    VK_QUEUE_FAMILY_IGNORED,                 // uint32_t srcQueueFamilyIndex;
                    VK_QUEUE_FAMILY_IGNORED,                 // uint32_t dstQueueFamilyIndex;
                    sboBuffer.get(),                         // VkBuffer buffer;
                    0u,                                      // VkDeviceSize offset;
                    sizeof(tessLevel)                        // VkDeviceSize size;
                };

                vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                      (VkDependencyFlags)0, 0, nullptr, 1, &stagingsboUpdateBarrier, 0, nullptr);
                VkBufferCopy sboBufferCopy = {0u, 0u, sizeof(tessLevel)};
                vk.cmdCopyBuffer(*cmdBuffer, stagingSboBuffer.get(), sboBuffer.get(), 1u, &sboBufferCopy);
                vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                      VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT, (VkDependencyFlags)0, 0,
                                      nullptr, 1, &sboUpdateBarrier, 0, nullptr);
            }

            vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);
            vk.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipelineLayout, 0u, 1,
                                     &*descriptorSet, 0u, nullptr);
            {
                const VkDeviceSize bindingOffset = 0;
                vk.cmdBindVertexBuffers(*cmdBuffer, 0u, 1u, &vertexBuffer.get(), &bindingOffset);
                vk.cmdBindIndexBuffer(*cmdBuffer, *indexBuffer, 0, VK_INDEX_TYPE_UINT32);
            }
        }

        // Begin renderpass
        {
            const VkClearValue clearValue =
                makeClearValueColorF32(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);

            VkRect2D zeroRect = {{
                                     0,
                                     0,
                                 },
                                 {
                                     0,
                                     0,
                                 }};
            vector<VkRect2D> renderAreas;
            for (uint32_t i = 0; i < m_physicalDeviceCount; i++)
                renderAreas.push_back(zeroRect);

            // Render completely if there is only 1 device
            if (m_physicalDeviceCount == 1u)
            {
                renderAreas[0].extent.width  = (int32_t)renderSize.x();
                renderAreas[0].extent.height = (int32_t)renderSize.y();
            }
            else
            {
                // Split into 2 vertical halves
                renderAreas[firstDeviceID].extent.width  = (int32_t)renderSize.x() / 2;
                renderAreas[firstDeviceID].extent.height = (int32_t)renderSize.y();
                renderAreas[secondDeviceID]              = renderAreas[firstDeviceID];
                renderAreas[secondDeviceID].offset.x     = (int32_t)renderSize.x() / 2;
            }

            const VkDeviceGroupRenderPassBeginInfo deviceGroupRPBeginInfo = {
                VK_STRUCTURE_TYPE_DEVICE_GROUP_RENDER_PASS_BEGIN_INFO, nullptr,
                (uint32_t)((1 << m_physicalDeviceCount) - 1), m_physicalDeviceCount, &renderAreas[0]};

            const VkRenderPassBeginInfo passBeginParams = {
                VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,                         // sType
                (m_testMode & TEST_MODE_SFR) ? &deviceGroupRPBeginInfo : nullptr, // pNext
                *renderPass,                                                      // renderPass
                *framebuffer,                                                     // framebuffer
                {{0, 0}, {renderSize.x(), renderSize.y()}},                       // renderArea
                1u,                                                               // clearValueCount
                &clearValue,                                                      // pClearValues
            };
            vk.cmdBeginRenderPass(*cmdBuffer, &passBeginParams, VK_SUBPASS_CONTENTS_INLINE);
        }

        // Draw
        if (m_testMode & TEST_MODE_AFR)
        {
            vk.cmdSetDeviceMask(*cmdBuffer, 1 << secondDeviceID);
            vk.cmdDrawIndexed(*cmdBuffer, numIndices, 1u, 0, 0, 0);
        }
        else
        {
            vk.cmdSetDeviceMask(*cmdBuffer, ((1 << firstDeviceID) | (1 << secondDeviceID)));
            vk.cmdDrawIndexed(*cmdBuffer, numIndices, 1u, 0, 0, 0);
        }
        endRenderPass(vk, *cmdBuffer);

        // Change image layout for copy
        {
            const VkImageMemoryBarrier renderFinishBarrier = {
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,   // sType
                nullptr,                                  // pNext
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,     // outputMask
                VK_ACCESS_TRANSFER_READ_BIT,              // inputMask
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // oldLayout
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,     // newLayout
                queueFamilyIndex,                         // srcQueueFamilyIndex
                queueFamilyIndex,                         // dstQueueFamilyIndex
                *renderImage,                             // image
                {
                    VK_IMAGE_ASPECT_COLOR_BIT, // aspectMask
                    0u,                        // baseMipLevel
                    1u,                        // mipLevels
                    0u,                        // baseArraySlice
                    1u,                        // arraySize
                }                              // subresourceRange
            };
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  (VkDependencyFlags)0, 0, nullptr, 0, nullptr, 1, &renderFinishBarrier);
        }

        endCommandBuffer(vk, *cmdBuffer);

        // Submit & wait for completion
        {
            const uint32_t deviceMask = (1 << firstDeviceID) | (1 << secondDeviceID);
            submitBufferAndWaitForIdle(vk, cmdBuffer.get(), deviceMask);
            m_context.resetCommandPoolForVKSC(*m_deviceGroup, *cmdPool);
        }

        // Copy image from secondDeviceID in case of AFR and SFR(only if Peer memory as copy source is not allowed)
        if ((m_physicalDeviceCount > 1) && ((m_testMode & TEST_MODE_AFR) || (!isPeerMemAsCopySrcAllowed)))
        {
            Move<VkImage> peerImage;

            // Create and bind peer image
            {
                const VkImageCreateInfo peerImageParams = {
                    VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // sType
                    nullptr,                             // pNext
                    VK_IMAGE_CREATE_ALIAS_BIT,           // flags
                    VK_IMAGE_TYPE_2D,                    // imageType
                    colorFormat,                         // format
                    {renderSize.x(), renderSize.y(), 1}, // extent
                    1u,                                  // mipLevels
                    1u,                                  // arraySize
                    VK_SAMPLE_COUNT_1_BIT,               // samples
                    VK_IMAGE_TILING_OPTIMAL,             // tiling
                    imageUsageFlag,                      // usage
                    VK_SHARING_MODE_EXCLUSIVE,           // sharingMode
                    1u,                                  // queueFamilyIndexCount
                    &queueFamilyIndex,                   // pQueueFamilyIndices
                    VK_IMAGE_LAYOUT_UNDEFINED,           // initialLayout
                };
                peerImage = createImage(vk, *m_deviceGroup, &peerImageParams);

                VkBindImageMemoryDeviceGroupInfo devGroupBindInfo = {
                    VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_DEVICE_GROUP_INFO, // sType
                    nullptr,                                               // pNext
                    m_physicalDeviceCount,                                 // deviceIndexCount
                    &deviceIndices[0],                                     // pDeviceIndices
                    0u,                                                    // SFRRectCount
                    nullptr,                                               // pSFRRects
                };

                VkBindImageMemoryInfo bindInfo = {
                    VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO, // sType
                    &devGroupBindInfo,                        // pNext
                    peerImage.get(),                          // image
                    renderImageMemory.get(),                  // memory
                    0u,                                       // memoryOffset
                };
                VK_CHECK(vk.bindImageMemory2(*m_deviceGroup, 1, &bindInfo));
            }

            // Copy peer image (only needed in SFR case when peer memory as copy source is not allowed)
            {
                // Change layout on firstDeviceID
                {
                    const VkImageMemoryBarrier preCopyBarrier = {
                        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType  sType;
                        nullptr,                                // const void*  pNext;
                        0,                                      // VkAccessFlags  srcAccessMask;
                        VK_ACCESS_TRANSFER_WRITE_BIT,           // VkAccessFlags  dstAccessMask;
                        VK_IMAGE_LAYOUT_UNDEFINED,              // VkImageLayout  oldLayout;
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,   // VkImageLayout  newLayout;
                        VK_QUEUE_FAMILY_IGNORED,                // uint32_t  srcQueueFamilyIndex;
                        VK_QUEUE_FAMILY_IGNORED,                // uint32_t  dstQueueFamilyIndex;
                        *renderImage,                           // VkImage  image;
                        {
                            // VkImageSubresourceRange subresourceRange;
                            VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags  aspectMask;
                            0u,                        // uint32_t  baseMipLevel;
                            1u,                        // uint32_t  mipLevels;
                            0u,                        // uint32_t  baseArraySlice;
                            1u                         // uint32_t  arraySize;
                        }};

                    beginCommandBuffer(vk, *cmdBuffer);
                    vk.cmdSetDeviceMask(*cmdBuffer, 1 << firstDeviceID);
                    vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                          (VkDependencyFlags)0, 0, nullptr, 0, nullptr, 1u, &preCopyBarrier);
                    endCommandBuffer(vk, *cmdBuffer);

                    const uint32_t deviceMask = 1 << firstDeviceID;
                    submitBufferAndWaitForIdle(vk, cmdBuffer.get(), deviceMask);
                    m_context.resetCommandPoolForVKSC(*m_deviceGroup, *cmdPool);
                }

                // Copy Image from secondDeviceID to firstDeviceID
                {
                    // AFR: Copy entire image from secondDeviceID
                    // SFR: Copy the right half of image from secondDeviceID to firstDeviceID, so that the copy
                    // to a buffer below (for checking) does not require VK_PEER_MEMORY_FEATURE_COPY_SRC_BIT
                    int32_t imageOffsetX = (m_testMode & TEST_MODE_AFR) ? 0 : renderSize.x() / 2;
                    uint32_t imageExtentX =
                        (m_testMode & TEST_MODE_AFR) ? (uint32_t)renderSize.x() : (uint32_t)renderSize.x() / 2;

                    const VkImageCopy imageCopy = {{
                                                       VK_IMAGE_ASPECT_COLOR_BIT,
                                                       0, // mipLevel
                                                       0, // arrayLayer
                                                       1  // layerCount
                                                   },
                                                   {imageOffsetX, 0, 0},
                                                   {
                                                       VK_IMAGE_ASPECT_COLOR_BIT,
                                                       0, // mipLevel
                                                       0, // arrayLayer
                                                       1  // layerCount
                                                   },
                                                   {imageOffsetX, 0, 0},
                                                   {imageExtentX, (uint32_t)renderSize.y(), 1u}};

                    beginCommandBuffer(vk, *cmdBuffer);
                    vk.cmdSetDeviceMask(*cmdBuffer, 1 << secondDeviceID);
                    vk.cmdCopyImage(*cmdBuffer, *renderImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *peerImage,
                                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &imageCopy);
                    endCommandBuffer(vk, *cmdBuffer);

                    const uint32_t deviceMask = 1 << secondDeviceID;
                    submitBufferAndWaitForIdle(vk, cmdBuffer.get(), deviceMask);
                    m_context.resetCommandPoolForVKSC(*m_deviceGroup, *cmdPool);
                }

                // Change layout back on firstDeviceID
                {
                    const VkImageMemoryBarrier postCopyBarrier = {
                        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                        nullptr,                                // const void* pNext;
                        VK_ACCESS_TRANSFER_WRITE_BIT,           // VkAccessFlags srcAccessMask;
                        VK_ACCESS_TRANSFER_READ_BIT,            // VkAccessFlags dstAccessMask;
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,   // VkImageLayout oldLayout;
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,   // VkImageLayout newLayout;
                        VK_QUEUE_FAMILY_IGNORED,                // uint32_t srcQueueFamilyIndex;
                        VK_QUEUE_FAMILY_IGNORED,                // uint32_t dstQueueFamilyIndex;
                        *renderImage,                           // VkImage image;
                        {
                            // VkImageSubresourceRange subresourceRange;
                            VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
                            0u,                        // uint32_t baseMipLevel;
                            1u,                        // uint32_t mipLevels;
                            0u,                        // uint32_t baseArraySlice;
                            1u                         // uint32_t arraySize;
                        }};

                    beginCommandBuffer(vk, *cmdBuffer);
                    vk.cmdSetDeviceMask(*cmdBuffer, 1 << firstDeviceID);
                    vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                          VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, (VkDependencyFlags)0, 0, nullptr, 0,
                                          nullptr, 1u, &postCopyBarrier);
                    endCommandBuffer(vk, *cmdBuffer);

                    const uint32_t deviceMask = 1 << firstDeviceID;
                    submitBufferAndWaitForIdle(vk, cmdBuffer.get(), deviceMask);
                    m_context.resetCommandPoolForVKSC(*m_deviceGroup, *cmdPool);
                }
            }
        }

        // copy image to read buffer for checking
        {
            const VkDeviceSize imageSizeBytes = (VkDeviceSize)(sizeof(uint32_t) * renderSize.x() * renderSize.y());
            const VkBufferCreateInfo readImageBufferParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // sType
                nullptr,                              // pNext
                (VkBufferCreateFlags)0u,              // flags
                imageSizeBytes,                       // size
                VK_BUFFER_USAGE_TRANSFER_DST_BIT,     // usage
                VK_SHARING_MODE_EXCLUSIVE,            // sharingMode
                1u,                                   // queueFamilyIndexCount
                &queueFamilyIndex,                    // pQueueFamilyIndices
            };
            const Unique<VkBuffer> readImageBuffer(createBuffer(vk, *m_deviceGroup, &readImageBufferParams));
            const UniquePtr<Allocation> readImageBufferMemory(memAlloc.allocate(
                getBufferMemoryRequirements(vk, *m_deviceGroup, *readImageBuffer), MemoryRequirement::HostVisible));
            VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, *readImageBuffer, readImageBufferMemory->getMemory(),
                                         readImageBufferMemory->getOffset()));

            beginCommandBuffer(vk, *cmdBuffer);

            // Copy image to buffer
            {
                const VkBufferImageCopy copyParams = {
                    (VkDeviceSize)0u, // bufferOffset
                    renderSize.x(),   // bufferRowLength
                    renderSize.y(),   // bufferImageHeight
                    {
                        VK_IMAGE_ASPECT_COLOR_BIT,       // aspectMask
                        0u,                              // mipLevel
                        0u,                              // baseArrayLayer
                        1u,                              // layerCount
                    },                                   // imageSubresource
                    {0, 0, 0},                           // imageOffset
                    {renderSize.x(), renderSize.y(), 1u} // imageExtent
                };

                // Use a diffferent binding in SFR when peer memory as copy source is not allowed
                vk.cmdCopyImageToBuffer(*cmdBuffer, isPeerMemAsCopySrcAllowed ? *renderImage : *readImage,
                                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *readImageBuffer, 1u, &copyParams);

                const VkBufferMemoryBarrier copyFinishBarrier = {
                    VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // sType
                    nullptr,                                 // pNext
                    VK_ACCESS_TRANSFER_WRITE_BIT,            // srcAccessMask
                    VK_ACCESS_HOST_READ_BIT,                 // dstAccessMask
                    queueFamilyIndex,                        // srcQueueFamilyIndex
                    queueFamilyIndex,                        // dstQueueFamilyIndex
                    *readImageBuffer,                        // buffer
                    0u,                                      // offset
                    imageSizeBytes                           // size
                };
                vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                                      (VkDependencyFlags)0, 0, nullptr, 1, &copyFinishBarrier, 0, nullptr);
            }
            endCommandBuffer(vk, *cmdBuffer);

            // Submit & wait for completion
            {
                const uint32_t deviceMask = 1 << firstDeviceID;
                submitBufferAndWaitForIdle(vk, cmdBuffer.get(), deviceMask);
                m_context.resetCommandPoolForVKSC(*m_deviceGroup, *cmdPool);
            }

            // Read results and check against reference image
            if (m_drawTessellatedSphere)
            {
                const tcu::TextureFormat tcuFormat = vk::mapVkFormat(colorFormat);
                const tcu::ConstPixelBufferAccess resultAccess(tcuFormat, renderSize.x(), renderSize.y(), 1,
                                                               readImageBufferMemory->getHostPtr());
                invalidateAlloc(vk, *m_deviceGroup, *readImageBufferMemory);

                tcu::TextureLevel referenceImage;
                string refImage = m_fillModeNonSolid ? "vulkan/data/device_group/sphere.png" :
                                                       "vulkan/data/device_group/spherefilled.png";
                tcu::ImageIO::loadPNG(referenceImage, m_context.getTestContext().getArchive(), refImage.c_str());
                iterateResultSuccess =
                    tcu::fuzzyCompare(m_context.getTestContext().getLog(), "ImageComparison", "Image Comparison",
                                      referenceImage.getAccess(), resultAccess, 0.001f, tcu::COMPARE_LOG_RESULT);
            }
            else
            {
                const tcu::TextureFormat tcuFormat = vk::mapVkFormat(colorFormat);
                const tcu::ConstPixelBufferAccess resultAccess(tcuFormat, renderSize.x(), renderSize.y(), 1,
                                                               readImageBufferMemory->getHostPtr());
                invalidateAlloc(vk, *m_deviceGroup, *readImageBufferMemory);

                // Render reference and compare
                {
                    tcu::TextureLevel refImage(tcuFormat, (int32_t)renderSize.x(), (int32_t)renderSize.y());
                    const tcu::UVec4 threshold(0u);
                    const tcu::IVec3 posDeviation(1, 1, 0);

                    tcu::clear(refImage.getAccess(), clearColor);
                    renderReferenceTriangle(refImage.getAccess(), triVertices,
                                            m_context.getDeviceProperties().limits.subPixelPrecisionBits);

                    iterateResultSuccess = tcu::intThresholdPositionDeviationCompare(
                        m_context.getTestContext().getLog(), "ComparisonResult", "Image comparison result",
                        refImage.getAccess(), resultAccess, threshold, posDeviation, false, tcu::COMPARE_LOG_RESULT);
                }
            }
        }

        if (!iterateResultSuccess)
            return tcu::TestStatus::fail("Image comparison failed");
    }

    return tcu::TestStatus(QP_TEST_RESULT_PASS, "Device group verification passed");
}

template <class Instance>
class DeviceGroupTestCase : public TestCase
{
public:
    DeviceGroupTestCase(tcu::TestContext &context, const char *name, uint32_t mode)
        : TestCase(context, name)
        , m_testMode(mode)
    {
    }

private:
    uint32_t m_testMode;

    TestInstance *createInstance(Context &context) const
    {
        return new Instance(context, m_testMode);
    }

    void checkSupport(Context &context) const
    {
        if (std::is_same_v<Instance, DeviceGroupTestInstance>)
        {
            context.requireInstanceFunctionality("VK_KHR_device_group_creation");
            context.requireDeviceFunctionality("VK_KHR_device_group");

            if (m_testMode & TEST_MODE_DEDICATED)
                context.requireDeviceFunctionality("VK_KHR_dedicated_allocation");

            const auto &vki                 = context.getInstanceInterface();
            const tcu::CommandLine &cmdLine = context.getTestContext().getCommandLine();
            const auto properties           = enumeratePhysicalDeviceGroups(vki, context.getInstance());
            const int kGroupId              = cmdLine.getVKDeviceGroupId();
            const int kGroupIndex           = kGroupId - 1;
            const int kDevId                = cmdLine.getVKDeviceId();
            const int kDevIndex             = kDevId - 1;

            if (kGroupId < 1 || static_cast<size_t>(kGroupId) > properties.size())
            {
                std::ostringstream msg;
                msg << "Invalid device group id " << kGroupId << " (only " << properties.size()
                    << " device groups found)";
                TCU_THROW(NotSupportedError, msg.str());
            }

            auto physicalDeviceCount = properties[kGroupIndex].physicalDeviceCount;

            if ((m_testMode & TEST_MODE_PEER_FETCH) && physicalDeviceCount < 2)
                TCU_THROW(NotSupportedError, "Peer fetching needs more than 1 physical device.");

            if (!(m_testMode & TEST_MODE_AFR) || (physicalDeviceCount > 1))
            {
                if (!de::contains(context.getDeviceExtensions(), std::string("VK_KHR_bind_memory2")))
                    TCU_THROW(NotSupportedError, "Missing extension: VK_KHR_bind_memory2");
            }

            if (kDevId < 1 || static_cast<uint32_t>(kDevId) > physicalDeviceCount)
            {
                std::ostringstream msg;
                msg << "Device id " << kDevId << " invalid for group " << kGroupId << " (group " << kGroupId << " has "
                    << physicalDeviceCount << " devices)";
                TCU_THROW(NotSupportedError, msg.str());
            }

            VkPhysicalDevice physicalDevice                = properties[kGroupIndex].physicalDevices[kDevIndex];
            VkPhysicalDeviceFeatures enabledDeviceFeatures = getPhysicalDeviceFeatures(vki, physicalDevice);

            if ((m_testMode & TEST_MODE_TESSELLATION) && static_cast<bool>(!enabledDeviceFeatures.tessellationShader))
                TCU_THROW(NotSupportedError, "Tessellation is not supported.");

            if ((m_testMode & TEST_MODE_LINEFILL) && static_cast<bool>(!enabledDeviceFeatures.fillModeNonSolid))
                TCU_THROW(NotSupportedError, "Line polygon mode is not supported.");
        }
    }

    void initPrograms(vk::SourceCollections &programCollection) const
    {
        programCollection.glslSources.add("vert")
            << glu::VertexSource("#version 430\n"
                                 "layout(location = 0) in vec4 in_Position;\n"
                                 "out gl_PerVertex { vec4 gl_Position; float gl_PointSize; };\n"
                                 "void main() {\n"
                                 "    gl_Position = in_Position;\n"
                                 "    gl_PointSize = 1.0;\n"
                                 "}\n");

        if (m_testMode & TEST_MODE_TESSELLATION)
        {
            programCollection.glslSources.add("tesc") << glu::TessellationControlSource(
                "#version 450\n"
                "#extension GL_EXT_tessellation_shader : require\n"
                "layout(vertices=3) out;\n"
                "layout(set=0, binding=1) buffer tessLevel { \n"
                "  float tessLvl;\n"
                "};\n"
                "void main()\n"
                "{\n"
                "  gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;\n"
                "  if (gl_InvocationID == 0) {\n"
                "    for (int i = 0; i < 4; i++)\n"
                "      gl_TessLevelOuter[i] = tessLvl;\n"
                "    for (int i = 0; i < 2; i++)\n"
                "      gl_TessLevelInner[i] = tessLvl;\n"
                "  }\n"
                "}\n");

            programCollection.glslSources.add("tese")
                << glu::TessellationEvaluationSource("#version 450\n"
                                                     "#extension GL_EXT_tessellation_shader : require\n"
                                                     "layout(triangles) in;\n"
                                                     "layout(equal_spacing) in;\n"
                                                     "layout(ccw) in;\n"
                                                     "void main()\n"
                                                     "{\n"
                                                     "  vec4 pos = vec4(0, 0, 0, 0);\n"
                                                     "  vec3 tessCoord = gl_TessCoord.xyz;\n"
                                                     "  pos += tessCoord.z * gl_in[0].gl_Position;\n"
                                                     "  pos += tessCoord.x * gl_in[1].gl_Position;\n"
                                                     "  pos += tessCoord.y * gl_in[2].gl_Position;\n"
                                                     "  vec3 sign = sign(pos.xyz);\n"
                                                     "  pos.xyz = 0.785398 - abs(pos.xyz) * 1.5707963;\n"
                                                     "  pos.xyz = (1 - tan(pos.xyz))/2.0;\n"
                                                     "  pos.xyz = (sign * pos.xyz) / length(pos.xyz);\n"
                                                     "  gl_Position = pos;\n"
                                                     "}\n");
        }

        programCollection.glslSources.add("frag")
            << glu::FragmentSource("#version 430\n"
                                   "layout(location = 0) out vec4 out_FragColor;\n"
                                   "layout(std140, set=0, binding=0) uniform bufferData { \n"
                                   "    vec4 color;\n"
                                   "};\n"
                                   "void main()\n"
                                   "{\n"
                                   "    out_FragColor = color;\n"
                                   "}\n");
    }
};

enum ComputeTestModeType
{
    COMPUTE_TEST_MODE_SPLIT_DISPATCH     = 1 << 0, //!< Equivalent to SFR
    COMPUTE_TEST_MODE_ALTERNATE_DISPATCH = 1 << 1, //!< Equivalent to AFR
    COMPUTE_TEST_MODE_HOSTMEMORY         = 1 << 2, //!< Use host memory for resources
    COMPUTE_TEST_MODE_DEDICATED          = 1 << 3, //!< Use dedicated memory allocations
    COMPUTE_TEST_MODE_PEER_MEMORY        = 1 << 4, //!< Memory fetch from peer
};

class DeviceGroupComputeTestInstance : public TestInstance
{
public:
    DeviceGroupComputeTestInstance(Context &context, uint32_t mode);
    ~DeviceGroupComputeTestInstance(void);

private:
    void init(void);
    uint32_t getMemoryIndex(uint32_t memoryTypeBits, uint32_t memoryPropertyFlag);
    bool isPeerFetchAllowed(uint32_t memoryTypeIndex, uint32_t firstdeviceID, uint32_t seconddeviceID);
    void submitBufferAndWaitForIdle(const vk::DeviceInterface &vk, VkCommandBuffer cmdBuf, uint32_t deviceMask);

    virtual tcu::TestStatus iterate(void);

    const InstanceWrapper m_instance;
    DeviceWrapper m_deviceGroup;

    uint32_t m_physicalDeviceCount;
    VkQueue m_deviceGroupQueue;
    vector<VkPhysicalDevice> m_physicalDevices;
    uint32_t m_queueFamilyIndex;

    uint32_t m_testMode;
    bool m_useHostMemory;
    bool m_useDedicated;
    bool m_usePeerMemory;
    bool m_subsetAllocation;
};

DeviceGroupComputeTestInstance::DeviceGroupComputeTestInstance(Context &context, const uint32_t mode)
    : TestInstance(context)
    , m_instance(createCustomInstanceFromContext(context))
    , m_physicalDeviceCount(0)
    , m_deviceGroupQueue(VK_NULL_HANDLE)
    , m_testMode(mode)
    , m_useHostMemory(m_testMode & COMPUTE_TEST_MODE_HOSTMEMORY)
    , m_useDedicated(m_testMode & COMPUTE_TEST_MODE_DEDICATED)
    , m_usePeerMemory(m_testMode & COMPUTE_TEST_MODE_PEER_MEMORY)
    , m_subsetAllocation(true)
{
    init();
}

DeviceGroupComputeTestInstance::~DeviceGroupComputeTestInstance()
{
}

uint32_t DeviceGroupComputeTestInstance::getMemoryIndex(const uint32_t memoryTypeBits,
                                                        const uint32_t memoryPropertyFlag)
{
    const VkPhysicalDeviceMemoryProperties deviceMemProps =
        getPhysicalDeviceMemoryProperties(m_instance.getDriver(), m_deviceGroup.getPhysicalDevice());
    for (uint32_t memoryTypeNdx = 0; memoryTypeNdx < deviceMemProps.memoryTypeCount; memoryTypeNdx++)
    {
        if ((memoryTypeBits & (1u << memoryTypeNdx)) != 0 &&
            (deviceMemProps.memoryTypes[memoryTypeNdx].propertyFlags & memoryPropertyFlag) == memoryPropertyFlag)
            return memoryTypeNdx;
    }
    TCU_THROW(NotSupportedError, "No compatible memory type found");
}

bool DeviceGroupComputeTestInstance::isPeerFetchAllowed(uint32_t memoryTypeIndex, uint32_t firstdeviceID,
                                                        uint32_t seconddeviceID)
{
    VkPeerMemoryFeatureFlags peerMemFeatures1;
    VkPeerMemoryFeatureFlags peerMemFeatures2;
    const DeviceInterface &vk(m_deviceGroup.getDriver());
    const VkPhysicalDeviceMemoryProperties deviceMemProps1 =
        getPhysicalDeviceMemoryProperties(m_instance.getDriver(), m_physicalDevices[firstdeviceID]);
    const VkPhysicalDeviceMemoryProperties deviceMemProps2 =
        getPhysicalDeviceMemoryProperties(m_instance.getDriver(), m_physicalDevices[seconddeviceID]);

    vk.getDeviceGroupPeerMemoryFeatures(*m_deviceGroup, deviceMemProps2.memoryTypes[memoryTypeIndex].heapIndex,
                                        firstdeviceID, seconddeviceID, &peerMemFeatures1);
    vk.getDeviceGroupPeerMemoryFeatures(*m_deviceGroup, deviceMemProps1.memoryTypes[memoryTypeIndex].heapIndex,
                                        seconddeviceID, firstdeviceID, &peerMemFeatures2);

    return (peerMemFeatures1 & VK_PEER_MEMORY_FEATURE_GENERIC_SRC_BIT) &&
           (peerMemFeatures2 & VK_PEER_MEMORY_FEATURE_GENERIC_SRC_BIT);
}

void DeviceGroupComputeTestInstance::submitBufferAndWaitForIdle(const vk::DeviceInterface &vk, VkCommandBuffer cmdBuf,
                                                                uint32_t deviceMask)
{
    submitCommandsAndWait(vk, *m_deviceGroup, m_deviceGroupQueue, cmdBuf, true, deviceMask);
    VK_CHECK(vk.deviceWaitIdle(*m_deviceGroup));
}

void DeviceGroupComputeTestInstance::init(void)
{
    if (!m_context.isInstanceFunctionalitySupported("VK_KHR_device_group_creation"))
        TCU_THROW(NotSupportedError,
                  "Device Group tests are not supported, no device group creation extension present.");

    if (!m_context.isDeviceFunctionalitySupported("VK_KHR_device_group"))
        TCU_THROW(NotSupportedError, "Missing extension: VK_KHR_device_group");

    vector<string> deviceExtensions;

    if (!isCoreDeviceExtension(m_context.getUsedApiVersion(), "VK_KHR_device_group"))
        deviceExtensions.push_back("VK_KHR_device_group");

    if (m_useDedicated)
    {
        if (!m_context.isDeviceFunctionalitySupported("VK_KHR_dedicated_allocation"))
            TCU_THROW(NotSupportedError, "Missing extension: VK_KHR_dedicated_allocation");

        if (!isCoreDeviceExtension(m_context.getUsedApiVersion(), "VK_KHR_dedicated_allocation"))
            deviceExtensions.push_back("VK_KHR_dedicated_allocation");
    }

    const InstanceInterface &instanceDriver = m_instance.getDriver();

    m_queueFamilyIndex        = m_context.getComputeQueueFamilyIndex();
    const float queuePriority = 1.0f;
    vector<const char *> extensionPtrs;

    {
        const tcu::CommandLine &cmdLine = m_context.getTestContext().getCommandLine();
        const vector<vk::VkPhysicalDeviceGroupProperties> properties =
            enumeratePhysicalDeviceGroups(instanceDriver, m_instance);
        const int kGroupId    = cmdLine.getVKDeviceGroupId();
        const int kGroupIndex = kGroupId - 1;
        const int kDevId      = cmdLine.getVKDeviceId();
        const int kDevIndex   = kDevId - 1;

        if (kGroupId < 1 || static_cast<size_t>(kGroupId) > properties.size())
        {
            std::ostringstream msg;
            msg << "Invalid device group id " << kGroupId << " (only " << properties.size() << " device groups found)";
            TCU_THROW(NotSupportedError, msg.str());
        }

        m_physicalDeviceCount = properties[kGroupIndex].physicalDeviceCount;
        for (uint32_t idx = 0; idx < m_physicalDeviceCount; idx++)
        {
            m_physicalDevices.push_back(properties[kGroupIndex].physicalDevices[idx]);
        }

        if (m_usePeerMemory && m_physicalDeviceCount < 2)
            TCU_THROW(NotSupportedError, "Peer fetching needs more than 1 physical device.");

        if (!(m_testMode & COMPUTE_TEST_MODE_ALTERNATE_DISPATCH) || (m_physicalDeviceCount > 1))
        {
            if (!de::contains(m_context.getDeviceExtensions().begin(), m_context.getDeviceExtensions().end(),
                              std::string("VK_KHR_bind_memory2")))
                TCU_THROW(NotSupportedError, "Missing extension: VK_KHR_bind_memory2");
            if (!isCoreDeviceExtension(m_context.getUsedApiVersion(), "VK_KHR_bind_memory2"))
                deviceExtensions.push_back("VK_KHR_bind_memory2");
        }

        const VkDeviceQueueCreateInfo deviceQueueCreateInfo = {
            VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, // VkStructureType             sType;
            nullptr,                                    // const void*                 pNext;
            (VkDeviceQueueCreateFlags)0u,               // VkDeviceQueueCreateFlags    flags;
            m_queueFamilyIndex,                         // uint32_t                    queueFamilyIndex;
            1u,                                         // uint32_t                    queueCount;
            &queuePriority,                             // const float*                pQueuePriorities;
        };

        VkDeviceGroupDeviceCreateInfo deviceGroupInfo = {
            VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO, // VkStructureType            sType;
            nullptr,                                           // const void*                pNext;
            properties[kGroupIndex].physicalDeviceCount,       // uint32_t                   physicalDeviceCount;
            properties[kGroupIndex].physicalDevices            // const VkPhysicalDevice*    pPhysicalDevices;
        };

        if (kDevId < 1 || static_cast<uint32_t>(kDevId) > m_physicalDeviceCount)
        {
            std::ostringstream msg;
            msg << "Device id " << kDevId << " invalid for group " << kGroupId << " (group " << kGroupId << " has "
                << m_physicalDeviceCount << " devices)";
            TCU_THROW(NotSupportedError, msg.str());
        }

        VkPhysicalDevice physicalDevice                = properties[kGroupIndex].physicalDevices[kDevIndex];
        VkPhysicalDeviceFeatures enabledDeviceFeatures = getPhysicalDeviceFeatures(instanceDriver, physicalDevice);
        m_subsetAllocation                             = properties[kGroupIndex].subsetAllocation;

        uint32_t queueFamilyPropertyCount = 0;
        instanceDriver.getPhysicalDeviceQueueFamilyProperties(physicalDevice, &queueFamilyPropertyCount, nullptr);
        std::vector<VkQueueFamilyProperties> queueFamilyProperties(queueFamilyPropertyCount);
        instanceDriver.getPhysicalDeviceQueueFamilyProperties(physicalDevice, &queueFamilyPropertyCount,
                                                              queueFamilyProperties.data());
        if (m_queueFamilyIndex >= queueFamilyPropertyCount)
            TCU_THROW(NotSupportedError, "Compute queue family index out of bounds for this physical device.");

        extensionPtrs.resize(deviceExtensions.size());
        for (size_t ndx = 0; ndx < deviceExtensions.size(); ++ndx)
            extensionPtrs[ndx] = deviceExtensions[ndx].c_str();

        const VkDeviceCreateInfo deviceCreateInfo = {
            VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, // VkStructureType                    sType;
            &deviceGroupInfo,                     // const void*                        pNext;
            (VkDeviceCreateFlags)0u,              // VkDeviceCreateFlags                flags;
            1,                                    // uint32_t                           queueCreateInfoCount;
            &deviceQueueCreateInfo,               // const VkDeviceQueueCreateInfo*     pQueueCreateInfos;
            0u,                                   // uint32_t                           enabledLayerCount;
            nullptr,                              // const char* const*                 ppEnabledLayerNames;
            (uint32_t)extensionPtrs.size(),       // uint32_t                           enabledExtensionCount;
            (extensionPtrs.empty() ? nullptr :
                                     &extensionPtrs[0]), // const char* const*                 ppEnabledExtensionNames;
            &enabledDeviceFeatures,                      // const VkPhysicalDeviceFeatures*    pEnabledFeatures;
        };

        m_deviceGroup = m_instance.createCustomDevice(physicalDevice, &deviceCreateInfo);
    }

    m_deviceGroupQueue = getDeviceQueue(m_deviceGroup.getDriver(), *m_deviceGroup, m_queueFamilyIndex, 0);
}

tcu::TestStatus DeviceGroupComputeTestInstance::iterate(void)
{
    const DeviceInterface &vk = m_deviceGroup.getDriver();

    const tcu::UVec2 renderSize(256, 256);
    const VkFormat colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    const tcu::Vec4 drawColor(1.0f, 1.0f, 0.0f, 1.0f); // The color to write in compute shader

    vk::Allocator &memAlloc   = m_deviceGroup.getAllocator();
    bool iterateResultSuccess = false;

    // Loop through all physical devices in the device group
    for (uint32_t physDevID = 0; physDevID < m_physicalDeviceCount; physDevID++)
    {
        const uint32_t firstDeviceID  = physDevID;
        const uint32_t secondDeviceID = (firstDeviceID + 1) % m_physicalDeviceCount;
        vector<uint32_t> deviceIndices(m_physicalDeviceCount);

        // Setup allocation mask
        const uint32_t allocDeviceMask =
            m_subsetAllocation ? (1 << firstDeviceID) | (1 << secondDeviceID) : (1 << m_physicalDeviceCount) - 1;

        for (uint32_t i = 0; i < m_physicalDeviceCount; i++)
            deviceIndices[i] = i;
        deviceIndices[firstDeviceID]  = secondDeviceID;
        deviceIndices[secondDeviceID] = firstDeviceID;

        // Resource handlers
        de::MovePtr<Allocation> stagingUniformBufferMemory;
        vk::Move<vk::VkDeviceMemory> uniformBufferMemory;
        vk::Move<vk::VkDeviceMemory> storageImageMemory;

        Move<VkBuffer> stagingUniformBuffer;
        Move<VkBuffer> uniformBuffer;
        Move<VkImage> storageImage;

        Move<VkDescriptorSetLayout> descriptorSetLayout;
        Move<VkDescriptorPool> descriptorPool;
        Move<VkDescriptorSet> descriptorSet;

        Move<VkPipelineLayout> pipelineLayout;
        Move<VkPipeline> pipeline;
        Move<VkImageView> storageImageView;

        Move<VkCommandPool> cmdPool;
        Move<VkCommandBuffer> cmdBuffer;

        // Memory allocation structures
        VkMemoryDedicatedAllocateInfo dedicatedAllocInfo = {
            VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, // VkStructureType    sType;
            nullptr,                                          // const void*        pNext;
            VK_NULL_HANDLE,                                   // VkImage            image;
            VK_NULL_HANDLE                                    // VkBuffer           buffer;
        };

        VkMemoryAllocateFlagsInfo allocDeviceMaskInfo = {
            VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,   // VkStructureType          sType;
            m_useDedicated ? &dedicatedAllocInfo : nullptr, // const void*              pNext;
            VK_MEMORY_ALLOCATE_DEVICE_MASK_BIT,             // VkMemoryAllocateFlags    flags;
            allocDeviceMask,                                // uint32_t                 deviceMask;
        };

        VkMemoryAllocateInfo allocInfo = {
            VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, // VkStructureType    sType;
            &allocDeviceMaskInfo,                   // const void*        pNext;
            0u,                                     // VkDeviceSize       allocationSize;
            0u,                                     // uint32_t           memoryTypeIndex;
        };

        {
            const VkBufferCreateInfo stagingParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // VkStructureType        sType;
                nullptr,                              // const void*            pNext;
                0u,                                   // VkBufferCreateFlags    flags;
                (VkDeviceSize)sizeof(drawColor),      // VkDeviceSize           size;
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,     // VkBufferUsageFlags     usage;
                VK_SHARING_MODE_EXCLUSIVE,            // VkSharingMode          sharingMode;
                1u,                                   // uint32_t               queueFamilyIndexCount;
                &m_queueFamilyIndex,                  // const uint32_t*        pQueueFamilyIndices;
            };
            stagingUniformBuffer       = createBuffer(vk, *m_deviceGroup, &stagingParams);
            stagingUniformBufferMemory = memAlloc.allocate(
                getBufferMemoryRequirements(vk, *m_deviceGroup, *stagingUniformBuffer), MemoryRequirement::HostVisible);
            VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, *stagingUniformBuffer, stagingUniformBufferMemory->getMemory(),
                                         stagingUniformBufferMemory->getOffset()));

            void *uniformBufPtr = stagingUniformBufferMemory->getHostPtr();
            std::memcpy(uniformBufPtr, &drawColor[0], sizeof(drawColor));
            flushAlloc(vk, *m_deviceGroup, *stagingUniformBufferMemory);
        }

        {
            const VkBufferCreateInfo uniformParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,                                  // VkStructureType        sType;
                nullptr,                                                               // const void*            pNext;
                0u,                                                                    // VkBufferCreateFlags    flags;
                (VkDeviceSize)sizeof(drawColor),                                       // VkDeviceSize           size;
                VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, // VkBufferUsageFlags     usage;
                VK_SHARING_MODE_EXCLUSIVE, // VkSharingMode          sharingMode;
                1u,                        // uint32_t               queueFamilyIndexCount;
                &m_queueFamilyIndex,       // const uint32_t*        pQueueFamilyIndices;
            };
            uniformBuffer = createBuffer(vk, *m_deviceGroup, &uniformParams);

            VkMemoryRequirements memReqs = getBufferMemoryRequirements(vk, *m_deviceGroup, uniformBuffer.get());
            uint32_t memoryTypeNdx       = getMemoryIndex(memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

            dedicatedAllocInfo.buffer = uniformBuffer.get();
            allocInfo.allocationSize  = memReqs.size;
            allocInfo.memoryTypeIndex = memoryTypeNdx;
            uniformBufferMemory       = allocateMemory(vk, *m_deviceGroup, &allocInfo);

            if (m_usePeerMemory && !isPeerFetchAllowed(memoryTypeNdx, firstDeviceID, secondDeviceID))
                TCU_THROW(NotSupportedError, "Peer memory fetch is not supported.");

            if (m_usePeerMemory)
            {
                VkBindBufferMemoryDeviceGroupInfo devGroupBindInfo = {
                    VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_DEVICE_GROUP_INFO, // VkStructureType    sType;
                    nullptr,                                                // const void*        pNext;
                    m_physicalDeviceCount,                                  // uint32_t           deviceIndexCount;
                    &deviceIndices[0],                                      // const uint32_t*    pDeviceIndices;
                };

                VkBindBufferMemoryInfo bindInfo = {
                    VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, // VkStructureType    sType;
                    &devGroupBindInfo,                         // const void*        pNext;
                    uniformBuffer.get(),                       // VkBuffer           buffer;
                    uniformBufferMemory.get(),                 // VkDeviceMemory     memory;
                    0u,                                        // VkDeviceSize       memoryOffset;
                };
                VK_CHECK(vk.bindBufferMemory2(*m_deviceGroup, 1, &bindInfo));
            }
            else
            {
                VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, uniformBuffer.get(), uniformBufferMemory.get(), 0));
            }
        }

        {
            VkImageCreateFlags imageCreateFlags = VK_IMAGE_CREATE_ALIAS_BIT;
            if ((m_testMode & COMPUTE_TEST_MODE_SPLIT_DISPATCH) && (m_physicalDeviceCount > 1))
            {
                imageCreateFlags |= VK_IMAGE_CREATE_SPLIT_INSTANCE_BIND_REGIONS_BIT;
            }

            const VkImageCreateInfo imageParams = {
                VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,                          // VkStructureType          sType;
                nullptr,                                                      // const void*              pNext;
                imageCreateFlags,                                             // VkImageCreateFlags       flags;
                VK_IMAGE_TYPE_2D,                                             // VkImageType              imageType;
                colorFormat,                                                  // VkFormat                 format;
                {renderSize.x(), renderSize.y(), 1},                          // VkExtent3D               extent;
                1u,                                                           // uint32_t                 mipLevels;
                1u,                                                           // uint32_t                 arrayLayers;
                VK_SAMPLE_COUNT_1_BIT,                                        // VkSampleCountFlagBits    samples;
                VK_IMAGE_TILING_OPTIMAL,                                      // VkImageTiling            tiling;
                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, // VkImageUsageFlags        usage;
                VK_SHARING_MODE_EXCLUSIVE,                                    // VkSharingMode            sharingMode;
                1u,                        // uint32_t                 queueFamilyIndexCount;
                &m_queueFamilyIndex,       // const uint32_t*          pQueueFamilyIndices;
                VK_IMAGE_LAYOUT_UNDEFINED, // VkImageLayout            initialLayout;
            };

            storageImage = createImage(vk, *m_deviceGroup, &imageParams);

            dedicatedAllocInfo.image     = *storageImage;
            dedicatedAllocInfo.buffer    = VK_NULL_HANDLE;
            VkMemoryRequirements memReqs = getImageMemoryRequirements(vk, *m_deviceGroup, storageImage.get());
            uint32_t memoryTypeNdx =
                getMemoryIndex(memReqs.memoryTypeBits, m_useHostMemory ? 0 : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

            allocInfo.allocationSize  = memReqs.size;
            allocInfo.memoryTypeIndex = memoryTypeNdx;
            storageImageMemory        = allocateMemory(vk, *m_deviceGroup, &allocInfo);

            // Bind image memory. Handle split region bindings if split dispatch is used
            if ((m_testMode & COMPUTE_TEST_MODE_SPLIT_DISPATCH) && (m_physicalDeviceCount > 1))
            {
                VkRect2D zeroRect = {{0, 0}, {0, 0}};
                vector<VkRect2D> sfrRects(m_physicalDeviceCount * m_physicalDeviceCount, zeroRect);

                // Split into 2 vertical halves for binding
                sfrRects[firstDeviceID * m_physicalDeviceCount + firstDeviceID].extent.width  = renderSize.x() / 2;
                sfrRects[firstDeviceID * m_physicalDeviceCount + firstDeviceID].extent.height = renderSize.y();
                sfrRects[firstDeviceID * m_physicalDeviceCount + secondDeviceID] =
                    sfrRects[firstDeviceID * m_physicalDeviceCount + firstDeviceID];
                sfrRects[firstDeviceID * m_physicalDeviceCount + secondDeviceID].offset.x = renderSize.x() / 2;

                sfrRects[secondDeviceID * m_physicalDeviceCount + firstDeviceID] =
                    sfrRects[firstDeviceID * m_physicalDeviceCount + firstDeviceID];
                sfrRects[secondDeviceID * m_physicalDeviceCount + secondDeviceID] =
                    sfrRects[firstDeviceID * m_physicalDeviceCount + secondDeviceID];

                VkBindImageMemoryDeviceGroupInfo devGroupBindInfo = {
                    VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_DEVICE_GROUP_INFO, // VkStructureType    sType;
                    nullptr,                                               // const void*        pNext;
                    0u,                                                    // uint32_t           deviceIndexCount;nt
                    nullptr,                                               // const uint32_t*    pDeviceIndices;
                    m_physicalDeviceCount * m_physicalDeviceCount, // uint32_t           splitInstanceBindRegionCount;
                    &sfrRects[0],                                  // const VkRect2D*    pSplitInstanceBindRegions;
                };

                VkBindImageMemoryInfo bindInfo = {
                    VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO, // VkStructureType    sType;
                    &devGroupBindInfo,                        // const void*        pNext;
                    *storageImage,                            // VkImage            image;
                    storageImageMemory.get(),                 // VkDeviceMemory     memory;
                    0u,                                       // VkDeviceSize       memoryOffset;
                };
                VK_CHECK(vk.bindImageMemory2(*m_deviceGroup, 1, &bindInfo));
            }
            else
            {
                VK_CHECK(vk.bindImageMemory(*m_deviceGroup, *storageImage, storageImageMemory.get(), 0));
            }
        }

        {
            const VkImageViewCreateInfo viewParams = {
                VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, // VkStructureType            sType;
                nullptr,                                  // const void*                pNext;
                0u,                                       // VkImageViewCreateFlags     flags;
                *storageImage,                            // VkImage                    image;
                VK_IMAGE_VIEW_TYPE_2D,                    // VkImageViewType            viewType;
                colorFormat,                              // VkFormat                   format;
                {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_B,
                 VK_COMPONENT_SWIZZLE_A},                    // VkComponentMapping         components;
                {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u}, // VkImageSubresourceRange    subresourceRange;
            };
            storageImageView = createImageView(vk, *m_deviceGroup, &viewParams);
        }

        {
            const VkDescriptorSetLayoutBinding bindings[] = {
                {0u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                {1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};

            const VkDescriptorSetLayoutCreateInfo layoutParams = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                                  nullptr, 0u, DE_LENGTH_OF_ARRAY(bindings), bindings};
            descriptorSetLayout = createDescriptorSetLayout(vk, *m_deviceGroup, &layoutParams);

            const VkDescriptorPoolSize poolSizes[]      = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1u},
                                                           {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1u}};
            const VkDescriptorPoolCreateInfo poolParams = {
                VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,     // VkStructureType                sType;
                nullptr,                                           // const void*                    pNext;
                VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, // VkDescriptorPoolCreateFlags    flags;
                1u,                                                // uint32_t                       maxSets;
                DE_LENGTH_OF_ARRAY(poolSizes),                     // uint32_t                       poolSizeCount;
                poolSizes                                          // const VkDescriptorPoolSize*    pPoolSizes;
            };
            descriptorPool = createDescriptorPool(vk, *m_deviceGroup, &poolParams);

            const VkDescriptorSetAllocateInfo allocSetParams = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr,
                                                                *descriptorPool, 1u, &descriptorSetLayout.get()};
            descriptorSet = allocateDescriptorSet(vk, *m_deviceGroup, &allocSetParams);

            const VkDescriptorImageInfo imgInfo  = {VK_NULL_HANDLE, *storageImageView, VK_IMAGE_LAYOUT_GENERAL};
            const VkDescriptorBufferInfo bufInfo = {*uniformBuffer, 0, sizeof(drawColor)};

            const VkWriteDescriptorSet writes[] = {
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, *descriptorSet, 0u, 0u, 1u,
                 VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &imgInfo, nullptr, nullptr},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, *descriptorSet, 1u, 0u, 1u,
                 VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &bufInfo, nullptr}};
            vk.updateDescriptorSets(*m_deviceGroup, DE_LENGTH_OF_ARRAY(writes), writes, 0u, nullptr);
        }

        {
            const VkPipelineLayoutCreateInfo layoutParams = {
                VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, // VkStructureType                 sType;
                nullptr,                                       // const void*                     pNext;
                0u,                                            // VkPipelineLayoutCreateFlags     flags;
                1u,                                            // uint32_t                        setLayoutCount;
                &descriptorSetLayout.get(),                    // const VkDescriptorSetLayout*    pSetLayouts;
                0u,     // uint32_t                        pushConstantRangeCount;
                nullptr // const VkPushConstantRange*      pPushConstantRanges;
            };
            pipelineLayout = createPipelineLayout(vk, *m_deviceGroup, &layoutParams);

            Move<VkShaderModule> compShaderModule =
                createShaderModule(vk, *m_deviceGroup, m_context.getBinaryCollection().get("comp"), 0);

            const VkPipelineShaderStageCreateInfo shaderStageParams = {
                VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, // VkStructureType                     sType;
                nullptr,                                             // const void*                         pNext;
                0u,                                                  // VkPipelineShaderStageCreateFlags    flags;
                VK_SHADER_STAGE_COMPUTE_BIT,                         // VkShaderStageFlagBits               stage;
                *compShaderModule,                                   // VkShaderModule                      module;
                "main",                                              // const char*                         pName;
                nullptr // const VkSpecializationInfo*         pSpecializationInfo;
            };

            const VkComputePipelineCreateInfo pipelineParams = {
                VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, // VkStructureType                    sType;
                nullptr,                                        // const void*                        pNext;
                0u,                                             // VkPipelineCreateFlags              flags;
                shaderStageParams,                              // VkPipelineShaderStageCreateInfo    stage;
                *pipelineLayout,                                // VkPipelineLayout                   layout;
                VK_NULL_HANDLE, // VkPipeline                         basePipelineHandle;
                0               // int32_t                            basePipelineIndex;
            };
            pipeline = createComputePipeline(vk, *m_deviceGroup, VK_NULL_HANDLE, &pipelineParams);
        }

        {
            const VkCommandPoolCreateInfo poolParams = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                                        VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                                        m_queueFamilyIndex};
            cmdPool                                  = createCommandPool(vk, *m_deviceGroup, &poolParams);

            const VkCommandBufferAllocateInfo bufParams = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr,
                                                           *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1u};
            cmdBuffer                                   = allocateCommandBuffer(vk, *m_deviceGroup, &bufParams);

            beginCommandBuffer(vk, *cmdBuffer);

            VkBufferCopy copyRegion = {0u, 0u, sizeof(drawColor)};
            vk.cmdCopyBuffer(*cmdBuffer, *stagingUniformBuffer, *uniformBuffer, 1u, &copyRegion);

            const VkBufferMemoryBarrier bufBarrier = {
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType    sType;
                nullptr,                                 // const void*        pNext;
                VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags      srcAccessMask;
                VK_ACCESS_UNIFORM_READ_BIT,              // VkAccessFlags      dstAccessMask;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           srcQueueFamilyIndex;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           dstQueueFamilyIndex;
                *uniformBuffer,                          // VkBuffer           buffer;
                0u,                                      // VkDeviceSize       offset;
                sizeof(drawColor)                        // VkDeviceSize       size;
            };

            const VkImageMemoryBarrier imgBarrierSetup = {
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,     // VkStructureType            sType;
                nullptr,                                    // const void*                pNext;
                0u,                                         // VkAccessFlags              srcAccessMask;
                VK_ACCESS_SHADER_WRITE_BIT,                 // VkAccessFlags              dstAccessMask;
                VK_IMAGE_LAYOUT_UNDEFINED,                  // VkImageLayout              oldLayout;
                VK_IMAGE_LAYOUT_GENERAL,                    // VkImageLayout              newLayout;
                VK_QUEUE_FAMILY_IGNORED,                    // uint32_t                   srcQueueFamilyIndex;
                VK_QUEUE_FAMILY_IGNORED,                    // uint32_t                   dstQueueFamilyIndex;
                *storageImage,                              // VkImage                    image;
                {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u} // VkImageSubresourceRange    subresourceRange;
            };

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1, &bufBarrier, 1,
                                  &imgBarrierSetup);

            vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
            vk.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipelineLayout, 0u, 1u,
                                     &*descriptorSet, 0u, nullptr);

            const uint32_t workGroupCountX = renderSize.x() / 16;
            const uint32_t workGroupCountY = renderSize.y() / 16;

            if (m_testMode & COMPUTE_TEST_MODE_ALTERNATE_DISPATCH)
            {
                vk.cmdSetDeviceMask(*cmdBuffer, 1 << secondDeviceID);
                vk.cmdDispatch(*cmdBuffer, workGroupCountX, workGroupCountY, 1);
            }
            else // SPLIT_DISPATCH
            {
                if (m_physicalDeviceCount == 1u)
                {
                    vk.cmdSetDeviceMask(*cmdBuffer, 1 << firstDeviceID);
                    vk.cmdDispatch(*cmdBuffer, workGroupCountX, workGroupCountY, 1);
                }
                else
                {
                    vk.cmdSetDeviceMask(*cmdBuffer, 1 << firstDeviceID);
                    vk.cmdDispatchBase(*cmdBuffer, 0, 0, 0, workGroupCountX / 2, workGroupCountY, 1);

                    vk.cmdSetDeviceMask(*cmdBuffer, 1 << secondDeviceID);
                    vk.cmdDispatchBase(*cmdBuffer, workGroupCountX / 2, 0, 0, workGroupCountX / 2, workGroupCountY, 1);
                }
            }

            // Reset mask to both so the layout transition happens globally
            vk.cmdSetDeviceMask(*cmdBuffer, (1 << firstDeviceID) | (1 << secondDeviceID));

            const VkImageMemoryBarrier imgBarrierRead = {
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,     // VkStructureType            sType;
                nullptr,                                    // const void*                pNext;
                VK_ACCESS_SHADER_WRITE_BIT,                 // VkAccessFlags              srcAccessMask;
                VK_ACCESS_TRANSFER_READ_BIT,                // VkAccessFlags              dstAccessMask;
                VK_IMAGE_LAYOUT_GENERAL,                    // VkImageLayout              oldLayout;
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,       // VkImageLayout              newLayout;
                VK_QUEUE_FAMILY_IGNORED,                    // uint32_t                   srcQueueFamilyIndex;
                VK_QUEUE_FAMILY_IGNORED,                    // uint32_t                   dstQueueFamilyIndex;
                *storageImage,                              // VkImage                    image;
                {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u} // VkImageSubresourceRange    subresourceRange;
            };
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                  0, nullptr, 0, nullptr, 1, &imgBarrierRead);

            endCommandBuffer(vk, *cmdBuffer);

            const uint32_t deviceMask = (1 << firstDeviceID) | (1 << secondDeviceID);
            submitBufferAndWaitForIdle(vk, *cmdBuffer, deviceMask);
            m_context.resetCommandPoolForVKSC(*m_deviceGroup, *cmdPool);
        }

        {
            const VkDeviceSize imageSizeBytes      = (VkDeviceSize)(sizeof(uint32_t) * renderSize.x() * renderSize.y());
            const VkBufferCreateInfo readBufParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // VkStructureType        sType;
                nullptr,                              // const void*            pNext;
                0u,                                   // VkBufferCreateFlags    flags;
                imageSizeBytes,                       // VkDeviceSize           size;
                VK_BUFFER_USAGE_TRANSFER_DST_BIT,     // VkBufferUsageFlags     usage;
                VK_SHARING_MODE_EXCLUSIVE,            // VkSharingMode          sharingMode;
                1u,                                   // uint32_t               queueFamilyIndexCount;
                &m_queueFamilyIndex,                  // const uint32_t*        pQueueFamilyIndices;
            };
            Move<VkBuffer> readImageBuffer                = createBuffer(vk, *m_deviceGroup, &readBufParams);
            de::MovePtr<Allocation> readImageBufferMemory = memAlloc.allocate(
                getBufferMemoryRequirements(vk, *m_deviceGroup, *readImageBuffer), MemoryRequirement::HostVisible);
            VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, *readImageBuffer, readImageBufferMemory->getMemory(),
                                         readImageBufferMemory->getOffset()));

            beginCommandBuffer(vk, *cmdBuffer);

            // Copy from image to buffer
            const VkBufferImageCopy copyParams = {
                0u,                                      // VkDeviceSize                bufferOffset;
                renderSize.x(),                          // uint32_t                    bufferRowLength;
                renderSize.y(),                          // uint32_t                    bufferImageHeight;
                {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u}, // VkImageSubresourceLayers    imageSubresource;
                {0, 0, 0},                               // VkOffset3D                  imageOffset;
                {renderSize.x(), renderSize.y(), 1u}     // VkExtent3D                  imageExtent;
            };

            uint32_t readDeviceID =
                (m_testMode & COMPUTE_TEST_MODE_ALTERNATE_DISPATCH) ? secondDeviceID : firstDeviceID;
            vk.cmdSetDeviceMask(*cmdBuffer, 1 << readDeviceID);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *storageImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *readImageBuffer,
                                    1u, &copyParams);

            const VkBufferMemoryBarrier readBarrier = {
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType    sType;
                nullptr,                                 // const void*        pNext;
                VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags      srcAccessMask;
                VK_ACCESS_HOST_READ_BIT,                 // VkAccessFlags      dstAccessMask;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           srcQueueFamilyIndex;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           dstQueueFamilyIndex;
                *readImageBuffer,                        // VkBuffer           buffer;
                0u,                                      // VkDeviceSize       offset;
                imageSizeBytes                           // VkDeviceSize       size;
            };
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr,
                                  1, &readBarrier, 0, nullptr);
            endCommandBuffer(vk, *cmdBuffer);

            submitBufferAndWaitForIdle(vk, *cmdBuffer, 1 << firstDeviceID);
            m_context.resetCommandPoolForVKSC(*m_deviceGroup, *cmdPool);

            invalidateAlloc(vk, *m_deviceGroup, *readImageBufferMemory);
            const tcu::ConstPixelBufferAccess resultAccess(vk::mapVkFormat(colorFormat), renderSize.x(), renderSize.y(),
                                                           1, readImageBufferMemory->getHostPtr());

            tcu::TextureLevel refImage(vk::mapVkFormat(colorFormat), (int32_t)renderSize.x(), (int32_t)renderSize.y());
            tcu::clear(refImage.getAccess(), drawColor);

            const tcu::UVec4 threshold(0u);
            const tcu::IVec3 posDeviation(0, 0, 0);
            iterateResultSuccess = tcu::intThresholdPositionDeviationCompare(
                m_context.getTestContext().getLog(), "ComparisonResult", "Image comparison result",
                refImage.getAccess(), resultAccess, threshold, posDeviation, false, tcu::COMPARE_LOG_RESULT);
        }

        if (!iterateResultSuccess)
            return tcu::TestStatus::fail("Compute output comparison failed");
    }

    return tcu::TestStatus(QP_TEST_RESULT_PASS, "Device group compute verification passed");
}

template <class Instance>
class DeviceGroupComputeTestCase : public TestCase
{
public:
    DeviceGroupComputeTestCase(tcu::TestContext &context, const char *name, uint32_t mode)
        : TestCase(context, name)
        , m_testMode(mode)
    {
    }

private:
    uint32_t m_testMode;

    TestInstance *createInstance(Context &context) const
    {
        return new Instance(context, m_testMode);
    }

    void initPrograms(vk::SourceCollections &programCollection) const
    {
        programCollection.glslSources.add("comp")
            << glu::ComputeSource("#version 450\n"
                                  "layout(local_size_x = 16, local_size_y = 16) in;\n"
                                  "layout(set = 0, binding = 0, rgba8) uniform writeonly image2D resultImage;\n"
                                  "layout(set = 0, binding = 1, std140) uniform bufferData { vec4 color; };\n"
                                  "void main() {\n"
                                  "    ivec2 pos = ivec2(gl_GlobalInvocationID.xy);\n"
                                  "    imageStore(resultImage, pos, color);\n"
                                  "}\n");
    }
};

enum TransferTestModeType
{
    TRANSFER_TEST_MODE_ALTERNATE_COPY = 1 << 0, //!< Equivalent to AFR
    TRANSFER_TEST_MODE_DEDICATED      = 1 << 1, //!< Use dedicated memory allocations
    TRANSFER_TEST_MODE_PEER_MEMORY    = 1 << 2, //!< Copy to and from peer memory
};

class DeviceGroupTransferTestInstance : public TestInstance
{
public:
    DeviceGroupTransferTestInstance(Context &context, uint32_t mode);
    ~DeviceGroupTransferTestInstance(void);

private:
    void init(void);
    uint32_t getMemoryIndex(uint32_t memoryTypeBits, uint32_t memoryPropertyFlag);
    bool isPeerCopyAllowed(uint32_t memoryTypeIndex, uint32_t firstdeviceID, uint32_t seconddeviceID);
    void submitBufferAndWaitForIdle(const vk::DeviceInterface &vk, VkCommandBuffer cmdBuf, uint32_t deviceMask);

    virtual tcu::TestStatus iterate(void);

    const InstanceWrapper m_instance;
    DeviceWrapper m_deviceGroup;

    uint32_t m_physicalDeviceCount;
    VkQueue m_deviceGroupQueue;
    vector<VkPhysicalDevice> m_physicalDevices;
    uint32_t m_queueFamilyIndex;

    uint32_t m_testMode;
    bool m_useDedicated;
    bool m_usePeerMemory;
    bool m_subsetAllocation;
};

DeviceGroupTransferTestInstance::DeviceGroupTransferTestInstance(Context &context, const uint32_t mode)
    : TestInstance(context)
    , m_instance(createCustomInstanceFromContext(context))
    , m_physicalDeviceCount(0)
    , m_deviceGroupQueue(VK_NULL_HANDLE)
    , m_testMode(mode)
    , m_useDedicated(m_testMode & TRANSFER_TEST_MODE_DEDICATED)
    , m_usePeerMemory(m_testMode & TRANSFER_TEST_MODE_PEER_MEMORY)
    , m_subsetAllocation(true)
{
    init();
}

DeviceGroupTransferTestInstance::~DeviceGroupTransferTestInstance()
{
}

uint32_t DeviceGroupTransferTestInstance::getMemoryIndex(const uint32_t memoryTypeBits,
                                                         const uint32_t memoryPropertyFlag)
{
    const VkPhysicalDeviceMemoryProperties deviceMemProps =
        getPhysicalDeviceMemoryProperties(m_instance.getDriver(), m_deviceGroup.getPhysicalDevice());
    for (uint32_t memoryTypeNdx = 0; memoryTypeNdx < deviceMemProps.memoryTypeCount; memoryTypeNdx++)
    {
        if ((memoryTypeBits & (1u << memoryTypeNdx)) != 0 &&
            (deviceMemProps.memoryTypes[memoryTypeNdx].propertyFlags & memoryPropertyFlag) == memoryPropertyFlag)
            return memoryTypeNdx;
    }
    TCU_THROW(NotSupportedError, "No compatible memory type found");
}

bool DeviceGroupTransferTestInstance::isPeerCopyAllowed(uint32_t memoryTypeIndex, uint32_t firstdeviceID,
                                                        uint32_t seconddeviceID)
{
    // Copies read the peer bound instance and write it back, so both directions are needed
    const VkPeerMemoryFeatureFlags requiredFeatures =
        VK_PEER_MEMORY_FEATURE_COPY_SRC_BIT | VK_PEER_MEMORY_FEATURE_COPY_DST_BIT;
    VkPeerMemoryFeatureFlags peerMemFeatures1;
    VkPeerMemoryFeatureFlags peerMemFeatures2;
    const DeviceInterface &vk(m_deviceGroup.getDriver());
    const VkPhysicalDeviceMemoryProperties deviceMemProps1 =
        getPhysicalDeviceMemoryProperties(m_instance.getDriver(), m_physicalDevices[firstdeviceID]);
    const VkPhysicalDeviceMemoryProperties deviceMemProps2 =
        getPhysicalDeviceMemoryProperties(m_instance.getDriver(), m_physicalDevices[seconddeviceID]);

    vk.getDeviceGroupPeerMemoryFeatures(*m_deviceGroup, deviceMemProps2.memoryTypes[memoryTypeIndex].heapIndex,
                                        firstdeviceID, seconddeviceID, &peerMemFeatures1);
    vk.getDeviceGroupPeerMemoryFeatures(*m_deviceGroup, deviceMemProps1.memoryTypes[memoryTypeIndex].heapIndex,
                                        seconddeviceID, firstdeviceID, &peerMemFeatures2);

    return ((peerMemFeatures1 & requiredFeatures) == requiredFeatures) &&
           ((peerMemFeatures2 & requiredFeatures) == requiredFeatures);
}

void DeviceGroupTransferTestInstance::submitBufferAndWaitForIdle(const vk::DeviceInterface &vk, VkCommandBuffer cmdBuf,
                                                                 uint32_t deviceMask)
{
    submitCommandsAndWait(vk, *m_deviceGroup, m_deviceGroupQueue, cmdBuf, true, deviceMask);
    VK_CHECK(vk.deviceWaitIdle(*m_deviceGroup));
}

void DeviceGroupTransferTestInstance::init(void)
{
    if (!m_context.isInstanceFunctionalitySupported("VK_KHR_device_group_creation"))
        TCU_THROW(NotSupportedError,
                  "Device Group tests are not supported, no device group creation extension present.");

    if (!m_context.isDeviceFunctionalitySupported("VK_KHR_device_group"))
        TCU_THROW(NotSupportedError, "Missing extension: VK_KHR_device_group");

    vector<string> deviceExtensions;

    if (!isCoreDeviceExtension(m_context.getUsedApiVersion(), "VK_KHR_device_group"))
        deviceExtensions.push_back("VK_KHR_device_group");

    if (m_useDedicated)
    {
        if (!m_context.isDeviceFunctionalitySupported("VK_KHR_dedicated_allocation"))
            TCU_THROW(NotSupportedError, "Missing extension: VK_KHR_dedicated_allocation");

        if (!isCoreDeviceExtension(m_context.getUsedApiVersion(), "VK_KHR_dedicated_allocation"))
            deviceExtensions.push_back("VK_KHR_dedicated_allocation");
    }

    const InstanceInterface &instanceDriver = m_instance.getDriver();

    // The device is created with a single queue taken from a transfer capable family, so the
    // whole test is recorded on a queue that may expose nothing but VK_QUEUE_TRANSFER_BIT.
    const int transferQueueFamilyIndex = m_context.getTransferQueueFamilyIndex();

    if (transferQueueFamilyIndex < 0)
        TCU_THROW(NotSupportedError, "No queue family with transfer capability found.");

    m_queueFamilyIndex        = (uint32_t)transferQueueFamilyIndex;
    const float queuePriority = 1.0f;
    vector<const char *> extensionPtrs;

    {
        const tcu::CommandLine &cmdLine = m_context.getTestContext().getCommandLine();
        const vector<vk::VkPhysicalDeviceGroupProperties> properties =
            enumeratePhysicalDeviceGroups(instanceDriver, m_instance);
        const int kGroupId    = cmdLine.getVKDeviceGroupId();
        const int kGroupIndex = kGroupId - 1;
        const int kDevId      = cmdLine.getVKDeviceId();
        const int kDevIndex   = kDevId - 1;

        if (kGroupId < 1 || static_cast<size_t>(kGroupId) > properties.size())
        {
            std::ostringstream msg;
            msg << "Invalid device group id " << kGroupId << " (only " << properties.size() << " device groups found)";
            TCU_THROW(NotSupportedError, msg.str());
        }

        m_physicalDeviceCount = properties[kGroupIndex].physicalDeviceCount;
        for (uint32_t idx = 0; idx < m_physicalDeviceCount; idx++)
        {
            m_physicalDevices.push_back(properties[kGroupIndex].physicalDevices[idx]);
        }

        if (m_usePeerMemory && m_physicalDeviceCount < 2)
            TCU_THROW(NotSupportedError, "Peer memory copies need more than 1 physical device.");

        // Only the peer bound destination buffer needs vkBindBufferMemory2
        if (m_usePeerMemory)
        {
            if (!de::contains(m_context.getDeviceExtensions().begin(), m_context.getDeviceExtensions().end(),
                              std::string("VK_KHR_bind_memory2")))
                TCU_THROW(NotSupportedError, "Missing extension: VK_KHR_bind_memory2");
            if (!isCoreDeviceExtension(m_context.getUsedApiVersion(), "VK_KHR_bind_memory2"))
                deviceExtensions.push_back("VK_KHR_bind_memory2");
        }

        const VkDeviceQueueCreateInfo deviceQueueCreateInfo = {
            VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, // VkStructureType             sType;
            nullptr,                                    // const void*                 pNext;
            (VkDeviceQueueCreateFlags)0u,               // VkDeviceQueueCreateFlags    flags;
            m_queueFamilyIndex,                         // uint32_t                    queueFamilyIndex;
            1u,                                         // uint32_t                    queueCount;
            &queuePriority,                             // const float*                pQueuePriorities;
        };

        VkDeviceGroupDeviceCreateInfo deviceGroupInfo = {
            VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO, // VkStructureType            sType;
            nullptr,                                           // const void*                pNext;
            properties[kGroupIndex].physicalDeviceCount,       // uint32_t                   physicalDeviceCount;
            properties[kGroupIndex].physicalDevices            // const VkPhysicalDevice*    pPhysicalDevices;
        };

        if (kDevId < 1 || static_cast<uint32_t>(kDevId) > m_physicalDeviceCount)
        {
            std::ostringstream msg;
            msg << "Device id " << kDevId << " invalid for group " << kGroupId << " (group " << kGroupId << " has "
                << m_physicalDeviceCount << " devices)";
            TCU_THROW(NotSupportedError, msg.str());
        }

        VkPhysicalDevice physicalDevice                = properties[kGroupIndex].physicalDevices[kDevIndex];
        VkPhysicalDeviceFeatures enabledDeviceFeatures = getPhysicalDeviceFeatures(instanceDriver, physicalDevice);
        m_subsetAllocation                             = properties[kGroupIndex].subsetAllocation;

        uint32_t queueFamilyPropertyCount = 0;
        instanceDriver.getPhysicalDeviceQueueFamilyProperties(physicalDevice, &queueFamilyPropertyCount, nullptr);
        std::vector<VkQueueFamilyProperties> queueFamilyProperties(queueFamilyPropertyCount);
        instanceDriver.getPhysicalDeviceQueueFamilyProperties(physicalDevice, &queueFamilyPropertyCount,
                                                              queueFamilyProperties.data());
        if (m_queueFamilyIndex >= queueFamilyPropertyCount ||
            !(queueFamilyProperties[m_queueFamilyIndex].queueFlags & VK_QUEUE_TRANSFER_BIT))
            TCU_THROW(NotSupportedError, "Transfer queue family index not usable on this physical device.");

        extensionPtrs.resize(deviceExtensions.size());
        for (size_t ndx = 0; ndx < deviceExtensions.size(); ++ndx)
            extensionPtrs[ndx] = deviceExtensions[ndx].c_str();

        const VkDeviceCreateInfo deviceCreateInfo = {
            VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, // VkStructureType                    sType;
            &deviceGroupInfo,                     // const void*                        pNext;
            (VkDeviceCreateFlags)0u,              // VkDeviceCreateFlags                flags;
            1,                                    // uint32_t                           queueCreateInfoCount;
            &deviceQueueCreateInfo,               // const VkDeviceQueueCreateInfo*     pQueueCreateInfos;
            0u,                                   // uint32_t                           enabledLayerCount;
            nullptr,                              // const char* const*                 ppEnabledLayerNames;
            (uint32_t)extensionPtrs.size(),       // uint32_t                           enabledExtensionCount;
            (extensionPtrs.empty() ? nullptr :
                                     &extensionPtrs[0]), // const char* const*                 ppEnabledExtensionNames;
            &enabledDeviceFeatures,                      // const VkPhysicalDeviceFeatures*    pEnabledFeatures;
        };

        m_deviceGroup = m_instance.createCustomDevice(physicalDevice, &deviceCreateInfo);
    }

    m_deviceGroupQueue = getDeviceQueue(m_deviceGroup.getDriver(), *m_deviceGroup, m_queueFamilyIndex, 0);
}

tcu::TestStatus DeviceGroupTransferTestInstance::iterate(void)
{
    const DeviceInterface &vk     = m_deviceGroup.getDriver();
    const VkDeviceSize bufferSize = 4096u;

    vk::Allocator &memAlloc = m_deviceGroup.getAllocator();
    vector<uint8_t> referenceData((size_t)bufferSize);

    for (size_t ndx = 0; ndx < referenceData.size(); ndx++)
        referenceData[ndx] = (uint8_t)(ndx & 0xFFu);

    // Loop through all physical devices in the device group
    for (uint32_t physDevID = 0; physDevID < m_physicalDeviceCount; physDevID++)
    {
        const uint32_t firstDeviceID  = physDevID;
        const uint32_t secondDeviceID = (firstDeviceID + 1) % m_physicalDeviceCount;
        vector<uint32_t> deviceIndices(m_physicalDeviceCount);

        // Setup allocation mask
        const uint32_t allocDeviceMask =
            m_subsetAllocation ? (1 << firstDeviceID) | (1 << secondDeviceID) : (1 << m_physicalDeviceCount) - 1;

        for (uint32_t i = 0; i < m_physicalDeviceCount; i++)
            deviceIndices[i] = i;
        deviceIndices[firstDeviceID]  = secondDeviceID;
        deviceIndices[secondDeviceID] = firstDeviceID;

        // Resource handlers
        de::MovePtr<Allocation> srcBufferMemory;
        de::MovePtr<Allocation> readBufferMemory;
        vk::Move<vk::VkDeviceMemory> dstBufferMemory;

        Move<VkBuffer> srcBuffer;
        Move<VkBuffer> dstBuffer;
        Move<VkBuffer> readBuffer;

        Move<VkCommandPool> cmdPool;
        Move<VkCommandBuffer> cmdBuffer;

        // Memory allocation structures
        VkMemoryDedicatedAllocateInfo dedicatedAllocInfo = {
            VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, // VkStructureType    sType;
            nullptr,                                          // const void*        pNext;
            VK_NULL_HANDLE,                                   // VkImage            image;
            VK_NULL_HANDLE                                    // VkBuffer           buffer;
        };

        VkMemoryAllocateFlagsInfo allocDeviceMaskInfo = {
            VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,   // VkStructureType          sType;
            m_useDedicated ? &dedicatedAllocInfo : nullptr, // const void*              pNext;
            VK_MEMORY_ALLOCATE_DEVICE_MASK_BIT,             // VkMemoryAllocateFlags    flags;
            allocDeviceMask,                                // uint32_t                 deviceMask;
        };

        VkMemoryAllocateInfo allocInfo = {
            VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, // VkStructureType    sType;
            &allocDeviceMaskInfo,                   // const void*        pNext;
            0u,                                     // VkDeviceSize       allocationSize;
            0u,                                     // uint32_t           memoryTypeIndex;
        };

        // Host visible source buffer holding the reference pattern. Host local heaps are not
        // multi instance, so the contents are visible to every physical device in the group.
        {
            const VkBufferCreateInfo srcParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // VkStructureType        sType;
                nullptr,                              // const void*            pNext;
                0u,                                   // VkBufferCreateFlags    flags;
                bufferSize,                           // VkDeviceSize           size;
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,     // VkBufferUsageFlags     usage;
                VK_SHARING_MODE_EXCLUSIVE,            // VkSharingMode          sharingMode;
                1u,                                   // uint32_t               queueFamilyIndexCount;
                &m_queueFamilyIndex,                  // const uint32_t*        pQueueFamilyIndices;
            };
            srcBuffer       = createBuffer(vk, *m_deviceGroup, &srcParams);
            srcBufferMemory = memAlloc.allocate(getBufferMemoryRequirements(vk, *m_deviceGroup, *srcBuffer),
                                                MemoryRequirement::HostVisible);
            VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, *srcBuffer, srcBufferMemory->getMemory(),
                                         srcBufferMemory->getOffset()));

            std::memcpy(srcBufferMemory->getHostPtr(), referenceData.data(), (size_t)bufferSize);
            flushAlloc(vk, *m_deviceGroup, *srcBufferMemory);
        }

        // Device local buffer the copy goes through. With peer memory the instance used by
        // the copying device is backed by the memory of the other device in the group.
        {
            const VkBufferCreateInfo dstParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,                                // VkStructureType        sType;
                nullptr,                                                             // const void*            pNext;
                0u,                                                                  // VkBufferCreateFlags    flags;
                bufferSize,                                                          // VkDeviceSize           size;
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, // VkBufferUsageFlags   usage;
                VK_SHARING_MODE_EXCLUSIVE, // VkSharingMode          sharingMode;
                1u,                        // uint32_t               queueFamilyIndexCount;
                &m_queueFamilyIndex,       // const uint32_t*        pQueueFamilyIndices;
            };
            dstBuffer = createBuffer(vk, *m_deviceGroup, &dstParams);

            VkMemoryRequirements memReqs = getBufferMemoryRequirements(vk, *m_deviceGroup, dstBuffer.get());
            uint32_t memoryTypeNdx       = getMemoryIndex(memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

            dedicatedAllocInfo.buffer = dstBuffer.get();
            allocInfo.allocationSize  = memReqs.size;
            allocInfo.memoryTypeIndex = memoryTypeNdx;
            dstBufferMemory           = allocateMemory(vk, *m_deviceGroup, &allocInfo);

            if (m_usePeerMemory && !isPeerCopyAllowed(memoryTypeNdx, firstDeviceID, secondDeviceID))
                TCU_THROW(NotSupportedError, "Peer memory copies are not supported.");

            if (m_usePeerMemory)
            {
                VkBindBufferMemoryDeviceGroupInfo devGroupBindInfo = {
                    VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_DEVICE_GROUP_INFO, // VkStructureType    sType;
                    nullptr,                                                // const void*        pNext;
                    m_physicalDeviceCount,                                  // uint32_t           deviceIndexCount;
                    &deviceIndices[0],                                      // const uint32_t*    pDeviceIndices;
                };

                VkBindBufferMemoryInfo bindInfo = {
                    VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, // VkStructureType    sType;
                    &devGroupBindInfo,                         // const void*        pNext;
                    dstBuffer.get(),                           // VkBuffer           buffer;
                    dstBufferMemory.get(),                     // VkDeviceMemory     memory;
                    0u,                                        // VkDeviceSize       memoryOffset;
                };
                VK_CHECK(vk.bindBufferMemory2(*m_deviceGroup, 1, &bindInfo));
            }
            else
            {
                VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, dstBuffer.get(), dstBufferMemory.get(), 0));
            }
        }

        // Host visible readback buffer
        {
            const VkBufferCreateInfo readParams = {
                VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // VkStructureType        sType;
                nullptr,                              // const void*            pNext;
                0u,                                   // VkBufferCreateFlags    flags;
                bufferSize,                           // VkDeviceSize           size;
                VK_BUFFER_USAGE_TRANSFER_DST_BIT,     // VkBufferUsageFlags     usage;
                VK_SHARING_MODE_EXCLUSIVE,            // VkSharingMode          sharingMode;
                1u,                                   // uint32_t               queueFamilyIndexCount;
                &m_queueFamilyIndex,                  // const uint32_t*        pQueueFamilyIndices;
            };
            readBuffer       = createBuffer(vk, *m_deviceGroup, &readParams);
            readBufferMemory = memAlloc.allocate(getBufferMemoryRequirements(vk, *m_deviceGroup, *readBuffer),
                                                 MemoryRequirement::HostVisible);
            VK_CHECK(vk.bindBufferMemory(*m_deviceGroup, *readBuffer, readBufferMemory->getMemory(),
                                         readBufferMemory->getOffset()));
        }

        {
            const VkCommandPoolCreateInfo poolParams = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                                        VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                                        m_queueFamilyIndex};
            cmdPool                                  = createCommandPool(vk, *m_deviceGroup, &poolParams);

            const VkCommandBufferAllocateInfo bufParams = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr,
                                                           *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1u};
            cmdBuffer                                   = allocateCommandBuffer(vk, *m_deviceGroup, &bufParams);

            const VkBufferCopy copyRegion = {0u, 0u, bufferSize};

            beginCommandBuffer(vk, *cmdBuffer);

            // The whole copy chain is executed by a single device of the group
            vk.cmdSetDeviceMask(*cmdBuffer, 1 << secondDeviceID);

            vk.cmdCopyBuffer(*cmdBuffer, *srcBuffer, *dstBuffer, 1u, &copyRegion);

            const VkBufferMemoryBarrier copyBarrier = {
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType    sType;
                nullptr,                                 // const void*        pNext;
                VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags      srcAccessMask;
                VK_ACCESS_TRANSFER_READ_BIT,             // VkAccessFlags      dstAccessMask;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           srcQueueFamilyIndex;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           dstQueueFamilyIndex;
                *dstBuffer,                              // VkBuffer           buffer;
                0u,                                      // VkDeviceSize       offset;
                bufferSize                               // VkDeviceSize       size;
            };
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                  nullptr, 1, &copyBarrier, 0, nullptr);

            vk.cmdCopyBuffer(*cmdBuffer, *dstBuffer, *readBuffer, 1u, &copyRegion);

            const VkBufferMemoryBarrier readBarrier = {
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType    sType;
                nullptr,                                 // const void*        pNext;
                VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags      srcAccessMask;
                VK_ACCESS_HOST_READ_BIT,                 // VkAccessFlags      dstAccessMask;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           srcQueueFamilyIndex;
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           dstQueueFamilyIndex;
                *readBuffer,                             // VkBuffer           buffer;
                0u,                                      // VkDeviceSize       offset;
                bufferSize                               // VkDeviceSize       size;
            };
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr,
                                  1, &readBarrier, 0, nullptr);

            endCommandBuffer(vk, *cmdBuffer);

            const uint32_t deviceMask = (1 << firstDeviceID) | (1 << secondDeviceID);
            submitBufferAndWaitForIdle(vk, *cmdBuffer, deviceMask);
            m_context.resetCommandPoolForVKSC(*m_deviceGroup, *cmdPool);
        }

        invalidateAlloc(vk, *m_deviceGroup, *readBufferMemory);

        if (std::memcmp(readBufferMemory->getHostPtr(), referenceData.data(), (size_t)bufferSize) != 0)
            return tcu::TestStatus::fail("Buffer copy comparison failed");
    }

    return tcu::TestStatus(QP_TEST_RESULT_PASS, "Device group transfer verification passed");
}

class DeviceGroupTransferTestCase : public TestCase
{
public:
    DeviceGroupTransferTestCase(tcu::TestContext &context, const char *name, uint32_t mode)
        : TestCase(context, name)
        , m_testMode(mode)
    {
    }

private:
    uint32_t m_testMode;

    TestInstance *createInstance(Context &context) const
    {
        return new DeviceGroupTransferTestInstance(context, m_testMode);
    }
};

} // namespace

class DeviceGroupTestRendering : public tcu::TestCaseGroup
{
public:
    DeviceGroupTestRendering(tcu::TestContext &testCtx, const std::string &name);
    ~DeviceGroupTestRendering(void) = default;
    void init(void);

private:
    DeviceGroupTestRendering(const DeviceGroupTestRendering &other);
    DeviceGroupTestRendering &operator=(const DeviceGroupTestRendering &other);
};

DeviceGroupTestRendering::DeviceGroupTestRendering(tcu::TestContext &testCtx, const std::string &name)
    : TestCaseGroup(testCtx, name.c_str())
{
    // Left blank on purpose
}

void DeviceGroupTestRendering::init(void)
{
#ifndef CTS_USES_VULKANSC
    // Test split frame rendering
    addChild(new DeviceGroupTestCase<DeviceGroupTestInstance>(m_testCtx, "sfr", TEST_MODE_SFR));
    // Test split frame rendering with render target in host memory
    addChild(
        new DeviceGroupTestCase<DeviceGroupTestInstance>(m_testCtx, "sfr_sys", TEST_MODE_SFR | TEST_MODE_HOSTMEMORY));
    // Test split frame rendering with dedicated memory allocations
    addChild(new DeviceGroupTestCase<DeviceGroupTestInstance>(m_testCtx, "sfr_dedicated",
                                                              TEST_MODE_SFR | TEST_MODE_DEDICATED));
    // Test split frame rendering with dedicated memory allocations and peer fetching
    addChild(new DeviceGroupTestCase<DeviceGroupTestInstance>(
        m_testCtx, "sfr_dedicated_peer", TEST_MODE_SFR | TEST_MODE_DEDICATED | TEST_MODE_PEER_FETCH));
#endif // CTS_USES_VULKANSC

    // Test alternate frame rendering
    addChild(new DeviceGroupTestCase<DeviceGroupTestInstance>(m_testCtx, "afr", TEST_MODE_AFR));
    // Test split frame rendering with render target in host memory
    addChild(
        new DeviceGroupTestCase<DeviceGroupTestInstance>(m_testCtx, "afr_sys", TEST_MODE_AFR | TEST_MODE_HOSTMEMORY));
    // Test split frame rendering with dedicated memory allocations
    addChild(new DeviceGroupTestCase<DeviceGroupTestInstance>(m_testCtx, "afr_dedicated",
                                                              TEST_MODE_AFR | TEST_MODE_DEDICATED));
    // Test split frame rendering with dedicated memory allocations and peer fetching
    addChild(new DeviceGroupTestCase<DeviceGroupTestInstance>(
        m_testCtx, "afr_dedicated_peer", TEST_MODE_AFR | TEST_MODE_DEDICATED | TEST_MODE_PEER_FETCH));

#ifndef CTS_USES_VULKANSC
    // Test split frame rendering with tessellated sphere
    addChild(new DeviceGroupTestCase<DeviceGroupTestInstance>(m_testCtx, "sfr_tessellated",
                                                              TEST_MODE_SFR | TEST_MODE_TESSELLATION |
                                                                  TEST_MODE_DEDICATED | TEST_MODE_PEER_FETCH));
    // Test split frame rendering with tessellated sphere with line segments
    addChild(new DeviceGroupTestCase<DeviceGroupTestInstance>(
        m_testCtx, "sfr_tessellated_linefill",
        TEST_MODE_SFR | TEST_MODE_TESSELLATION | TEST_MODE_LINEFILL | TEST_MODE_DEDICATED | TEST_MODE_PEER_FETCH));
#endif // CTS_USES_VULKANSC
    // Test alternate frame rendering with tesselated sphere
    addChild(new DeviceGroupTestCase<DeviceGroupTestInstance>(m_testCtx, "afr_tessellated",
                                                              TEST_MODE_AFR | TEST_MODE_TESSELLATION |
                                                                  TEST_MODE_DEDICATED | TEST_MODE_PEER_FETCH));
    // Test alternate frame rendering with tesselated sphere with line segments
    addChild(new DeviceGroupTestCase<DeviceGroupTestInstance>(
        m_testCtx, "afr_tessellated_linefill",
        TEST_MODE_AFR | TEST_MODE_TESSELLATION | TEST_MODE_LINEFILL | TEST_MODE_DEDICATED | TEST_MODE_PEER_FETCH));

#ifndef CTS_USES_VULKANSC
    // Test split dispatch
    addChild(new DeviceGroupComputeTestCase<DeviceGroupComputeTestInstance>(m_testCtx, "compute_split_dispatch",
                                                                            COMPUTE_TEST_MODE_SPLIT_DISPATCH));
    // Test split dispatch with dedicated memory allocations
    addChild(new DeviceGroupComputeTestCase<DeviceGroupComputeTestInstance>(
        m_testCtx, "compute_split_dispatch_dedicated", COMPUTE_TEST_MODE_SPLIT_DISPATCH | COMPUTE_TEST_MODE_DEDICATED));
    // Test split dispatch with dedicated memory allocations and peer fetching
    addChild(new DeviceGroupComputeTestCase<DeviceGroupComputeTestInstance>(
        m_testCtx, "compute_split_dispatch_peer", COMPUTE_TEST_MODE_SPLIT_DISPATCH | COMPUTE_TEST_MODE_PEER_MEMORY));
#endif // CTS_USES_VULKANSC

    // Test alternate dispatch
    addChild(new DeviceGroupComputeTestCase<DeviceGroupComputeTestInstance>(m_testCtx, "compute_alternate_dispatch",
                                                                            COMPUTE_TEST_MODE_ALTERNATE_DISPATCH));
    // Test alternate dispatch with dedicated memory allocations
    addChild(new DeviceGroupComputeTestCase<DeviceGroupComputeTestInstance>(
        m_testCtx, "compute_alternate_dispatch_dedicated",
        COMPUTE_TEST_MODE_ALTERNATE_DISPATCH | COMPUTE_TEST_MODE_DEDICATED));
    // Test alternate dispatch with dedicated memory allocations and peer fetching
    addChild(new DeviceGroupComputeTestCase<DeviceGroupComputeTestInstance>(
        m_testCtx, "compute_alternate_dispatch_peer",
        COMPUTE_TEST_MODE_ALTERNATE_DISPATCH | COMPUTE_TEST_MODE_PEER_MEMORY));

    // Test alternate copy on a transfer capable queue
    addChild(new DeviceGroupTransferTestCase(m_testCtx, "transfer_alternate_copy", TRANSFER_TEST_MODE_ALTERNATE_COPY));
    // Test alternate copy with dedicated memory allocations
    addChild(new DeviceGroupTransferTestCase(m_testCtx, "transfer_alternate_copy_dedicated",
                                             TRANSFER_TEST_MODE_ALTERNATE_COPY | TRANSFER_TEST_MODE_DEDICATED));
    // Test alternate copy to and from peer memory
    addChild(new DeviceGroupTransferTestCase(m_testCtx, "transfer_alternate_copy_peer",
                                             TRANSFER_TEST_MODE_ALTERNATE_COPY | TRANSFER_TEST_MODE_PEER_MEMORY));
}

tcu::TestCaseGroup *createTests(tcu::TestContext &testCtx, const std::string &name)
{
    return new DeviceGroupTestRendering(testCtx, name);
}
} // namespace vkt::DeviceGroup
