/*-------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2022 The Khronos Group Inc.
 * Copyright (c) 2022 NVIDIA Corporation.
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
 * \brief Ray Tracing Opacity Micromap Tests
 *//*--------------------------------------------------------------------*/

#include "vktRayTracingOpacityMicromapTests.hpp"
#include "vktTestCase.hpp"

#include "vkRayTracingUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkBuilderUtil.hpp"
#include "vkTypeUtil.hpp"
#include "vkBarrierUtil.hpp"

#include "deUniquePtr.hpp"
#include "deRandom.hpp"

#include "tcuStringTemplate.hpp"

#include <map>
#include <sstream>
#include <vector>
#include <iostream>
#include <cstring>

namespace vkt
{
namespace RayTracing
{

namespace
{

using namespace vk;

enum TestFlagBits
{
    TEST_FLAG_BIT_FORCE_OPAQUE_INSTANCE             = 1U << 0,
    TEST_FLAG_BIT_FORCE_OPAQUE_RAY_FLAG             = 1U << 1,
    TEST_FLAG_BIT_DISABLE_OPACITY_MICROMAP_INSTANCE = 1U << 2,
    TEST_FLAG_BIT_FORCE_2_STATE_INSTANCE            = 1U << 3,
    TEST_FLAG_BIT_FORCE_2_STATE_RAY_FLAG            = 1U << 4,
    TEST_FLAG_BIT_FORCE_NO_OPAQUE_INSTANCE          = 1U << 5,
    TEST_FLAG_BIT_NO_OPAQUE_RAY_FLAG                = 1U << 6,
    TEST_FLAG_BIT_CULL_OPAQUE_RAY_FLAG              = 1U << 7,
    TEST_FLAG_BIT_CULL_NO_OPAQUE_RAY_FLAG           = 1U << 8,
    TEST_FLAG_BIT_LAST                              = 1U << 9,
};

std::vector<std::string> testFlagBitNames = {
    "force_opaque_instance",  "force_opaque_ray_flag",  "disable_opacity_micromap_instance",
    "force_2_state_instance", "force_2_state_ray_flag", "force_no_opaque_instance",
    "no_opaque_ray_flag",     "cull_opaque_ray_flag",   "cull_no_opaque_ray_flag",
};

struct TestParams
{
    bool useSpecialIndex;
    bool nonZeroBase;
    bool nullMicromapHandle;
    uint32_t testFlagMask;
    uint32_t subdivisionLevel; // Must be 0 for useSpecialIndex
    uint32_t mode;             // Special index value if useSpecialIndex, 2 or 4 for number of states otherwise
    uint32_t seed;
    VkIndexType indexType;
    VkBuildAccelerationStructureFlagsKHR updateFlags; // ALLOW_OPACITY_MICROMAP_UPDATE_BIT_EXT or _DATA_UPDATE_BIT_EXT
};

class OpacityMicromapCase : public TestCase
{
public:
    OpacityMicromapCase(tcu::TestContext &testCtx, const std::string &name, const TestParams &params);
    virtual ~OpacityMicromapCase(void)
    {
    }

    virtual void checkSupport(Context &context) const;
    virtual void initPrograms(vk::SourceCollections &programCollection) const;
    virtual TestInstance *createInstance(Context &context) const;

protected:
    TestParams m_params;
};

class OpacityMicromapInstance : public TestInstance
{
public:
    OpacityMicromapInstance(Context &context, const TestParams &params);
    virtual ~OpacityMicromapInstance(void)
    {
    }

    virtual tcu::TestStatus iterate(void);

protected:
    TestParams m_params;
};

OpacityMicromapCase::OpacityMicromapCase(tcu::TestContext &testCtx, const std::string &name, const TestParams &params)
    : TestCase(testCtx, name)
    , m_params(params)
{
}

void OpacityMicromapCase::checkSupport(Context &context) const
{
    context.requireDeviceFunctionality("VK_KHR_acceleration_structure");
    context.requireDeviceFunctionality("VK_KHR_ray_tracing_pipeline");
    context.requireDeviceFunctionality("VK_EXT_opacity_micromap");

    const VkPhysicalDeviceAccelerationStructureFeaturesKHR &accelerationStructureFeaturesKHR =
        context.getAccelerationStructureFeatures();
    if (accelerationStructureFeaturesKHR.accelerationStructure == false)
        TCU_THROW(TestError,
                  "VK_KHR_ray_query requires VkPhysicalDeviceAccelerationStructureFeaturesKHR.accelerationStructure");

    const VkPhysicalDeviceOpacityMicromapFeaturesEXT &opacityMicromapFeaturesEXT =
        context.getOpacityMicromapFeaturesEXT();
    if (opacityMicromapFeaturesEXT.micromap == false)
        TCU_THROW(NotSupportedError, "Requires VkPhysicalDeviceOpacityMicromapFeaturesEXT.micromap");

    const VkPhysicalDeviceOpacityMicromapPropertiesEXT &opacityMicromapPropertiesEXT =
        context.getOpacityMicromapPropertiesEXT();

    if (!m_params.useSpecialIndex)
    {
        switch (m_params.mode)
        {
        case 2:
            if (m_params.subdivisionLevel > opacityMicromapPropertiesEXT.maxOpacity2StateSubdivisionLevel)
                TCU_THROW(NotSupportedError, "Requires a higher supported 2 state subdivision level");
            break;
        case 4:
            if (m_params.subdivisionLevel > opacityMicromapPropertiesEXT.maxOpacity4StateSubdivisionLevel)
                TCU_THROW(NotSupportedError, "Requires a higher supported 4 state subdivision level");
            break;
        default:
            DE_ASSERT(false);
            break;
        }

        if (m_params.updateFlags == VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_OPACITY_MICROMAP_UPDATE_BIT_EXT)
        {
            switch (m_params.mode == 2 ? 4u : 2u) // Complementary format used by the structural update
            {
            case 2:
                if (m_params.subdivisionLevel > opacityMicromapPropertiesEXT.maxOpacity2StateSubdivisionLevel)
                    TCU_THROW(NotSupportedError, "Requires a higher supported 2 state subdivision level");
                break;
            case 4:
                if (m_params.subdivisionLevel > opacityMicromapPropertiesEXT.maxOpacity4StateSubdivisionLevel)
                    TCU_THROW(NotSupportedError, "Requires a higher supported 4 state subdivision level");
                break;
            default:
                DE_ASSERT(false);
                break;
            }
        }
    }
}

void OpacityMicromapCase::initPrograms(vk::SourceCollections &programCollection) const
{
    const vk::ShaderBuildOptions buildOptions(programCollection.usedVulkanVersion, vk::SPIRV_VERSION_1_4, 0u, true);

    uint32_t numRays = levelToSubtriangles(m_params.subdivisionLevel);

    std::ostringstream layoutDecls;
    layoutDecls << "layout(set=0, binding=0) uniform accelerationStructureEXT topLevelAS;\n"
                << "layout(set=0, binding=1, std430) buffer RayOrigins {\n"
                << "  vec4 values[" << numRays << "];\n"
                << "} origins;\n"
                << "layout(set=0, binding=2, std430) buffer OutputModes {\n"
                << "  uint values[" << numRays << "];\n"
                << "} modes;\n";
    const auto layoutDeclsStr = layoutDecls.str();

    std::string flagsString = "gl_RayFlagsNoneEXT";

    if (m_params.testFlagMask & TEST_FLAG_BIT_FORCE_OPAQUE_RAY_FLAG)
        flagsString += " | gl_RayFlagsOpaqueEXT";

    if (m_params.testFlagMask & TEST_FLAG_BIT_NO_OPAQUE_RAY_FLAG)
        flagsString += " | gl_RayFlagsNoOpaqueEXT";

    if (m_params.testFlagMask & TEST_FLAG_BIT_FORCE_2_STATE_RAY_FLAG)
        flagsString += " | gl_RayFlagsForceOpacityMicromap2StateEXT";

    if (m_params.testFlagMask & TEST_FLAG_BIT_CULL_OPAQUE_RAY_FLAG)
        flagsString += " | gl_RayFlagsCullOpaqueEXT";

    if (m_params.testFlagMask & TEST_FLAG_BIT_CULL_NO_OPAQUE_RAY_FLAG)
        flagsString += " | gl_RayFlagsCullNoOpaqueEXT";

    std::ostringstream rgen;
    rgen << "#version 460 core\n"
         << "#extension GL_EXT_ray_tracing : require\n"
         << "#extension GL_EXT_opacity_micromap : require\n"
         << "\n"
         << "layout(location=0) rayPayloadEXT uint value;\n"
         << "\n"
         << layoutDeclsStr << "\n"
         << "void main()\n"
         << "{\n"
         << "  const uint  cullMask  = 0xFF;\n"
         << "  const vec3  origin    = origins.values[gl_LaunchIDEXT.x].xyz;\n"
         << "  const vec3  direction = vec3(0.0, 0.0, -1.0);\n"
         << "  const float tMin      = 0.0;\n"
         << "  const float tMax      = 2.0;\n"
         << "  value                 = 0xFFFFFFFF;\n"
         << "  traceRayEXT(topLevelAS, " << flagsString << ", cullMask, 0, 0, 0, origin, tMin, direction, tMax, 0);\n"
         << "  modes.values[gl_LaunchIDEXT.x] = value;\n"
         << "}\n";

    std::ostringstream ah;
    ah << "#version 460 core\n"
       << "#extension GL_EXT_ray_tracing : require\n"
       << "\n"
       << layoutDeclsStr << "\n"
       << "layout(location=0) rayPayloadInEXT uint value;\n"
       << "\n"
       << "void main()\n"
       << "{\n"
       << "  value = 1;\n"
       << "  terminateRayEXT;\n"
       << "}\n";

    std::ostringstream ch;
    ch << "#version 460 core\n"
       << "#extension GL_EXT_ray_tracing : require\n"
       << "\n"
       << layoutDeclsStr << "\n"
       << "layout(location=0) rayPayloadInEXT uint value;\n"
       << "\n"
       << "void main()\n"
       << "{\n"
       << "  if (value != 1) {\n" // If we didn't already run AH mark as CH
       << "    value = 2;\n"
       << "  }\n"
       << "}\n";

    std::ostringstream miss;
    miss << "#version 460 core\n"
         << "#extension GL_EXT_ray_tracing : require\n"
         << layoutDeclsStr << "\n"
         << "layout(location=0) rayPayloadInEXT uint value;\n"
         << "\n"
         << "void main()\n"
         << "{\n"
         << "  value = 0;\n"
         << "}\n";

    programCollection.glslSources.add("rgen") << glu::RaygenSource(updateRayTracingGLSL(rgen.str())) << buildOptions;
    programCollection.glslSources.add("miss") << glu::MissSource(updateRayTracingGLSL(miss.str())) << buildOptions;
    programCollection.glslSources.add("ah") << glu::AnyHitSource(updateRayTracingGLSL(ah.str())) << buildOptions;
    programCollection.glslSources.add("ch") << glu::ClosestHitSource(updateRayTracingGLSL(ch.str())) << buildOptions;
}

TestInstance *OpacityMicromapCase::createInstance(Context &context) const
{
    return new OpacityMicromapInstance(context, m_params);
}

OpacityMicromapInstance::OpacityMicromapInstance(Context &context, const TestParams &params)
    : TestInstance(context)
    , m_params(params)
{
}

tcu::Vec2 calcSubtriangleCentroid(const uint32_t index, const uint32_t subdivisionLevel)
{
    if (subdivisionLevel == 0)
    {
        return tcu::Vec2(1.0f / 3.0f, 1.0f / 3.0f);
    }

    uint32_t d = index;

    d = ((d >> 1) & 0x22222222u) | ((d << 1) & 0x44444444u) | (d & 0x99999999u);
    d = ((d >> 2) & 0x0c0c0c0cu) | ((d << 2) & 0x30303030u) | (d & 0xc3c3c3c3u);
    d = ((d >> 4) & 0x00f000f0u) | ((d << 4) & 0x0f000f00u) | (d & 0xf00ff00fu);
    d = ((d >> 8) & 0x0000ff00u) | ((d << 8) & 0x00ff0000u) | (d & 0xff0000ffu);

    uint32_t f = (d & 0xffffu) | ((d << 16) & ~d);

    f ^= (f >> 1) & 0x7fff7fffu;
    f ^= (f >> 2) & 0x3fff3fffu;
    f ^= (f >> 4) & 0x0fff0fffu;
    f ^= (f >> 8) & 0x00ff00ffu;

    uint32_t t = (f ^ d) >> 16;

    uint32_t iu = ((f & ~t) | (d & ~t) | (~d & ~f & t)) & 0xffffu;
    uint32_t iv = ((f >> 16) ^ d) & 0xffffu;
    uint32_t iw = ((~f & ~t) | (d & ~t) | (~d & f & t)) & ((1 << subdivisionLevel) - 1);

    const float scale = 1.0f / float(1 << subdivisionLevel);

    float u = (1.0f / 3.0f) * scale;
    float v = (1.0f / 3.0f) * scale;

    // we need to only look at "subdivisionLevel" bits
    iu = iu & ((1 << subdivisionLevel) - 1);
    iv = iv & ((1 << subdivisionLevel) - 1);
    iw = iw & ((1 << subdivisionLevel) - 1);

    bool upright = (iu & 1) ^ (iv & 1) ^ (iw & 1);
    if (!upright)
    {
        iu = iu + 1;
        iv = iv + 1;
    }

    if (upright)
    {
        return tcu::Vec2(u + (float)iu * scale, v + (float)iv * scale);
    }
    else
    {
        return tcu::Vec2((float)iu * scale - u, (float)iv * scale - v);
    }
}

tcu::TestStatus OpacityMicromapInstance::iterate(void)
{
    const auto &vki    = m_context.getInstanceInterface();
    const auto physDev = m_context.getPhysicalDevice();
    const auto &vkd    = m_context.getDeviceInterface();
    const auto device  = m_context.getDevice();
    auto &alloc        = m_context.getDefaultAllocator();
    const auto qIndex  = m_context.getUniversalQueueFamilyIndex();
    const auto queue   = m_context.getUniversalQueue();
    const auto stages  = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR |
                        VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR;

    // Command pool and buffer.
    const auto cmdPool      = makeCommandPool(vkd, device, qIndex);
    const auto cmdBufferPtr = allocateCommandBuffer(vkd, device, cmdPool.get(), VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    const auto cmdBuffer    = cmdBufferPtr.get();

    beginCommandBuffer(vkd, cmdBuffer);

    // Build acceleration structures.
    auto topLevelAS    = makeTopLevelAccelerationStructure();
    auto bottomLevelAS = makeBottomLevelAccelerationStructure();

    const auto triangleCount       = (m_params.nonZeroBase ? 2u : 1u);
    uint32_t numSubtriangles       = levelToSubtriangles(m_params.subdivisionLevel);
    uint32_t triangleMicromapBytes = (m_params.mode == 2) ? (numSubtriangles + 7) / 8 : (numSubtriangles + 3) / 4;
    uint32_t opacityMicromapBytes  = triangleMicromapBytes * triangleCount;

    // Generate random micromap data
    std::vector<uint8_t> opacityMicromapData;
    opacityMicromapData.reserve(opacityMicromapBytes);

    de::Random rnd(m_params.seed);

    while (opacityMicromapData.size() < opacityMicromapBytes)
    {
        opacityMicromapData.push_back(rnd.getUint8());
    }

    // Build a micromap (ignore infrastructure for now)
    // Create the buffer with the mask and index data
    // Allocate a fairly conservative bound for now
    const auto micromapDataBufferSize = static_cast<VkDeviceSize>(1024 + opacityMicromapBytes);
    const auto micromapDataBufferCreateInfo =
        makeBufferCreateInfo(micromapDataBufferSize, VK_BUFFER_USAGE_MICROMAP_BUILD_INPUT_READ_ONLY_BIT_EXT |
                                                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    BufferWithMemory micromapDataBuffer(vkd, device, alloc, micromapDataBufferCreateInfo,
                                        MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    auto &micromapDataBufferAlloc = micromapDataBuffer.getAllocation();
    void *micromapDataBufferData  = micromapDataBufferAlloc.getHostPtr();

    const int TriangleOffset = 0;
    const int IndexOffset    = 256;
    const int DataOffset     = 512;

    // Fill out VkMicromapUsageEXT with size information
    VkMicromapUsageEXT mmUsage = {};
    mmUsage.count              = triangleCount;
    mmUsage.subdivisionLevel   = m_params.subdivisionLevel;
    mmUsage.format =
        m_params.mode == 2 ? VK_OPACITY_MICROMAP_FORMAT_2_STATE_EXT : VK_OPACITY_MICROMAP_FORMAT_4_STATE_EXT;

    {
        uint8_t *data = static_cast<uint8_t *>(micromapDataBufferData);

        std::memset(data, 0, size_t(micromapDataBufferCreateInfo.size));

        DE_STATIC_ASSERT(sizeof(VkMicromapTriangleEXT) == 8);

        // Triangle information
        for (uint32_t i = 0u; i < triangleCount; ++i)
        {
            VkMicromapTriangleEXT *tri = (VkMicromapTriangleEXT *)(&data[TriangleOffset]) + i;
            tri->dataOffset            = triangleMicromapBytes * i;
            tri->subdivisionLevel      = uint16_t(mmUsage.subdivisionLevel);
            tri->format                = uint16_t(mmUsage.format);
        }

        // Micromap data
        {
            for (size_t i = 0; i < opacityMicromapData.size(); i++)
            {
                data[DataOffset + i] = opacityMicromapData[i];
            }
        }

        // Index information
        {
            const uint32_t indexValue = m_params.useSpecialIndex ? m_params.mode : 0u;
            switch (m_params.indexType)
            {
            case VK_INDEX_TYPE_UINT16:
                *((uint16_t *)&data[IndexOffset]) = static_cast<uint16_t>(indexValue);
                break;
            case VK_INDEX_TYPE_UINT32:
            default:
                *((uint32_t *)&data[IndexOffset]) = indexValue;
                break;
            }
        }
    }

    Move<VkMicromapEXT> micromap;
    de::MovePtr<BufferWithMemory> micromapBackingBufferPtr;
    de::MovePtr<BufferWithMemory> micromapScratchBufferPtr;

    // Build info reused for the update below
    VkMicromapBuildInfoEXT mmBuildInfo = {
        VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT,                // VkStructureType sType;
        nullptr,                                                  // const void* pNext;
        VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT,                    // VkMicromapTypeEXT type;
        0,                                                        // VkBuildMicromapFlagsEXT flags;
        VK_BUILD_MICROMAP_MODE_BUILD_EXT,                         // VkBuildMicromapModeEXT mode;
        VK_NULL_HANDLE,                                           // VkMicromapEXT dstMicromap;
        1,                                                        // uint32_t usageCountsCount;
        &mmUsage,                                                 // const VkMicromapUsageEXT* pUsageCounts;
        nullptr,                                                  // const VkMicromapUsageEXT* const* ppUsageCounts;
        makeDeviceOrHostAddressConstKHR(nullptr),                 // VkDeviceOrHostAddressConstKHR data;
        makeDeviceOrHostAddressKHR(nullptr),                      // VkDeviceOrHostAddressKHR scratchData;
        makeDeviceOrHostAddressConstKHR(nullptr),                 // VkDeviceOrHostAddressConstKHR triangleArray;
        static_cast<VkDeviceSize>(sizeof(VkMicromapTriangleEXT)), // VkDeviceSize triangleArrayStride;
    };

    VkMicromapBuildSizesInfoEXT sizeInfo = {
        VK_STRUCTURE_TYPE_MICROMAP_BUILD_SIZES_INFO_EXT, // VkStructureType sType;
        nullptr,                                         // const void* pNext;
        0,                                               // VkDeviceSize micromapSize;
        0,                                               // VkDeviceSize buildScratchSize;
        false,                                           // VkBool32 discardable;
    };

    vkd.getMicromapBuildSizesEXT(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &mmBuildInfo, &sizeInfo);

    const auto micromapBackingBufferCreateInfo = makeBufferCreateInfo(
        sizeInfo.micromapSize, VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    const auto micromapScratchBufferCreateInfo =
        makeBufferCreateInfo(sizeInfo.buildScratchSize,
                             VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);

    // Buffer handle filled in below once storage is allocated
    VkMicromapCreateInfoEXT maCreateInfo = {
        VK_STRUCTURE_TYPE_MICROMAP_CREATE_INFO_EXT, // VkStructureType sType;
        nullptr,                                    // const void* pNext;
        0,                                          // VkMicromapCreateFlagsEXT createFlags;
        VK_NULL_HANDLE,                             // VkBuffer buffer;
        0,                                          // VkDeviceSize offset;
        sizeInfo.micromapSize,                      // VkDeviceSize size;
        VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT,      // VkMicromapTypeEXT type;
        0ull                                        // VkDeviceAddress deviceAddress;
    };

    if (!m_params.nullMicromapHandle)
    {
        // Create the backing and scratch storage
        micromapBackingBufferPtr = de::MovePtr<BufferWithMemory>(
            new BufferWithMemory(vkd, device, alloc, micromapBackingBufferCreateInfo,
                                 MemoryRequirement::Local | MemoryRequirement::DeviceAddress));
        micromapScratchBufferPtr = de::MovePtr<BufferWithMemory>(
            new BufferWithMemory(vkd, device, alloc, micromapScratchBufferCreateInfo,
                                 MemoryRequirement::Local | MemoryRequirement::DeviceAddress));

        // Create the micromap itself
        maCreateInfo.buffer = micromapBackingBufferPtr->get();
        micromap            = vk::createMicromapEXT(vkd, device, &maCreateInfo);

        // Do the build
        mmBuildInfo.dstMicromap = *micromap;
        mmBuildInfo.data        = makeDeviceOrHostAddressConstKHR(vkd, device, micromapDataBuffer.get(), DataOffset);
        mmBuildInfo.triangleArray =
            makeDeviceOrHostAddressConstKHR(vkd, device, micromapDataBuffer.get(), TriangleOffset);
        mmBuildInfo.scratchData = makeDeviceOrHostAddressKHR(vkd, device, micromapScratchBufferPtr->get(), 0);

        vkd.cmdBuildMicromapsEXT(cmdBuffer, 1, &mmBuildInfo);

        {
            const auto memoryBarrier = makeMemoryBarrier2(
                VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT, VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_MICROMAP_READ_BIT_EXT);
            VkDependencyInfoKHR dependencyInfo = {
                VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR, // VkStructureType sType;
                nullptr,                               // const void* pNext;
                0u,                                    // VkDependencyFlags dependencyFlags;
                1u,                                    // uint32_t memoryBarrierCount;
                &memoryBarrier,                        // const VkMemoryBarrier2KHR* pMemoryBarriers;
                0u,                                    // uint32_t bufferMemoryBarrierCount;
                nullptr,                               // const VkBufferMemoryBarrier2KHR* pBufferMemoryBarriers;
                0u,                                    // uint32_t imageMemoryBarrierCount;
                nullptr,                               // const VkImageMemoryBarrier2KHR* pImageMemoryBarriers;
            };

            vkd.cmdPipelineBarrier2(cmdBuffer, &dependencyInfo);
        }
    }

    // Attach the micromap to the geometry
    VkAccelerationStructureTrianglesOpacityMicromapEXT opacityGeometryMicromap = {
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_TRIANGLES_OPACITY_MICROMAP_EXT, //VkStructureType sType;
        nullptr,                                                                 //void* pNext;
        m_params.indexType,                                                      //VkIndexType indexType;
        makeDeviceOrHostAddressConstKHR(vkd, device, micromapDataBuffer.get(),
                                        IndexOffset),     //VkDeviceOrHostAddressConstKHR indexBuffer;
        0u,                                               //VkDeviceSize indexStride;
        (m_params.nonZeroBase ? 1u : 0u),                 //uint32_t baseTriangle;
        m_params.nullMicromapHandle ? 0u : 1u,            //uint32_t usageCountsCount;
        m_params.nullMicromapHandle ? nullptr : &mmUsage, //const VkMicromapUsageEXT* pUsageCounts;
        nullptr,                                          //const VkMicromapUsageEXT* const* ppUsageCounts;
        *micromap                                         //VkMicromapEXT micromap;
    };

    const std::vector<tcu::Vec3> triangle = {
        tcu::Vec3(0.0f, 0.0f, 0.0f),
        tcu::Vec3(1.0f, 0.0f, 0.0f),
        tcu::Vec3(0.0f, 1.0f, 0.0f),
    };

    AccelerationStructBufferProperties bufferProps;
    bufferProps.props.residency = ResourceResidency::TRADITIONAL;

    de::SharedPtr<RaytracedGeometryBase> geometry =
        makeRaytracedGeometry(VK_GEOMETRY_TYPE_TRIANGLES_KHR, VK_FORMAT_R32G32B32_SFLOAT, VK_INDEX_TYPE_NONE_KHR);
    for (const auto &v : triangle)
        geometry->addVertex(v);
    geometry->setOpacityMicromap(&opacityGeometryMicromap);
    bottomLevelAS->addGeometry(geometry);

    VkBuildAccelerationStructureFlagsKHR blasBuildFlags = 0;
    if (m_params.testFlagMask & TEST_FLAG_BIT_DISABLE_OPACITY_MICROMAP_INSTANCE)
        blasBuildFlags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DISABLE_OPACITY_MICROMAPS_EXT;
    if (m_params.updateFlags != 0)
        blasBuildFlags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR | m_params.updateFlags;
    if (blasBuildFlags != 0)
        bottomLevelAS->setBuildFlags(blasBuildFlags);
    bottomLevelAS->createAndBuild(vkd, device, cmdBuffer, alloc, bufferProps);
    de::SharedPtr<BottomLevelAccelerationStructure> blasSharedPtr(bottomLevelAS.release());

    de::MovePtr<BufferWithMemory> updateDataBuffer;
    de::MovePtr<BufferWithMemory> updateMicromapBacking;
    de::MovePtr<BufferWithMemory> updateMicromapScratch;
    Move<VkMicromapEXT> updatedMicromap;
    uint32_t verifyMode                  = m_params.mode;
    uint32_t verifyTriangleMicromapBytes = triangleMicromapBytes;

    // replace the micromap and update BLAS in place
    if (m_params.updateFlags != 0)
    {
        DE_ASSERT(!m_params.useSpecialIndex);

        const bool structuralUpdate =
            (m_params.updateFlags == VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_OPACITY_MICROMAP_UPDATE_BIT_EXT);
        const uint32_t structuralMode =
            m_params.mode == 2 ? 4u : 2u; // Complementary format used by the structural update
        if (structuralUpdate)
            mmUsage.format =
                structuralMode == 2 ? VK_OPACITY_MICROMAP_FORMAT_2_STATE_EXT : VK_OPACITY_MICROMAP_FORMAT_4_STATE_EXT;

        verifyMode                  = structuralUpdate ? structuralMode : m_params.mode;
        verifyTriangleMicromapBytes = (verifyMode == 2) ? (numSubtriangles + 7) / 8 : (numSubtriangles + 3) / 4;
        const uint32_t updOpacityMicromapBytes = verifyTriangleMicromapBytes * triangleCount;

        de::Random rndUpdate(m_params.seed + 0x9E3779B9u);
        std::vector<uint8_t> newOpacityMicromapData;
        newOpacityMicromapData.reserve(updOpacityMicromapBytes);
        while (newOpacityMicromapData.size() < updOpacityMicromapBytes)
            newOpacityMicromapData.push_back(rndUpdate.getUint8());

        const uint32_t upTriangleOffset = 0u;
        const uint32_t upDataOffset     = 256u;
        const auto upDataBufferSize     = static_cast<VkDeviceSize>(upDataOffset + updOpacityMicromapBytes);
        const auto upDataBufferInfo =
            makeBufferCreateInfo(upDataBufferSize, VK_BUFFER_USAGE_MICROMAP_BUILD_INPUT_READ_ONLY_BIT_EXT |
                                                       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
        updateDataBuffer = de::MovePtr<BufferWithMemory>(new BufferWithMemory(
            vkd, device, alloc, upDataBufferInfo, MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress));
        {
            uint8_t *upDataPtr = static_cast<uint8_t *>(updateDataBuffer->getAllocation().getHostPtr());
            std::memset(upDataPtr, 0, static_cast<size_t>(upDataBufferSize));

            for (uint32_t i = 0u; i < triangleCount; ++i)
            {
                VkMicromapTriangleEXT *tri = (VkMicromapTriangleEXT *)(&upDataPtr[upTriangleOffset]) + i;
                tri->dataOffset            = verifyTriangleMicromapBytes * i;
                tri->subdivisionLevel      = uint16_t(mmUsage.subdivisionLevel);
                tri->format                = uint16_t(mmUsage.format);
            }

            std::memcpy(&upDataPtr[upDataOffset], newOpacityMicromapData.data(), newOpacityMicromapData.size());
            flushAlloc(vkd, device, updateDataBuffer->getAllocation());
        }

        VkMicromapBuildInfoEXT upBuildInfo = mmBuildInfo;
        upBuildInfo.flags                  = 0;
        upBuildInfo.mode                   = VK_BUILD_MICROMAP_MODE_BUILD_EXT;
        upBuildInfo.data = makeDeviceOrHostAddressConstKHR(vkd, device, updateDataBuffer->get(), upDataOffset);
        upBuildInfo.triangleArray =
            makeDeviceOrHostAddressConstKHR(vkd, device, updateDataBuffer->get(), upTriangleOffset);

        VkMicromapBuildSizesInfoEXT upSizeInfo = {
            VK_STRUCTURE_TYPE_MICROMAP_BUILD_SIZES_INFO_EXT, nullptr, 0, 0, false,
        };
        vkd.getMicromapBuildSizesEXT(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &upBuildInfo,
                                     &upSizeInfo);

        const auto upBackingBufferCreateInfo =
            makeBufferCreateInfo(upSizeInfo.micromapSize,
                                 VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
        const auto upScratchBufferCreateInfo =
            makeBufferCreateInfo(upSizeInfo.buildScratchSize,
                                 VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);

        updateMicromapBacking = de::MovePtr<BufferWithMemory>(
            new BufferWithMemory(vkd, device, alloc, upBackingBufferCreateInfo,
                                 MemoryRequirement::Local | MemoryRequirement::DeviceAddress));
        updateMicromapScratch = de::MovePtr<BufferWithMemory>(
            new BufferWithMemory(vkd, device, alloc, upScratchBufferCreateInfo,
                                 MemoryRequirement::Local | MemoryRequirement::DeviceAddress));

        VkMicromapCreateInfoEXT upCreateInfo = maCreateInfo;
        upCreateInfo.buffer                  = updateMicromapBacking->get();
        upCreateInfo.size                    = upSizeInfo.micromapSize;
        updatedMicromap                      = vk::createMicromapEXT(vkd, device, &upCreateInfo);

        upBuildInfo.dstMicromap = *updatedMicromap;
        upBuildInfo.scratchData = makeDeviceOrHostAddressKHR(vkd, device, updateMicromapScratch->get(), 0);

        {
            const auto preBuildBarrier = makeMemoryBarrier2(
                VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT | VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT,
                VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT | VK_ACCESS_2_MICROMAP_READ_BIT_EXT);
            VkDependencyInfoKHR preBuildDep = {
                VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR, nullptr, 0u, 1u, &preBuildBarrier, 0u, nullptr, 0u, nullptr};
            vkd.cmdPipelineBarrier2(cmdBuffer, &preBuildDep);
        }

        vkd.cmdBuildMicromapsEXT(cmdBuffer, 1, &upBuildInfo);

        {
            const auto mmToAsBarrier = makeMemoryBarrier2(
                VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT, VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_MICROMAP_READ_BIT_EXT);
            VkDependencyInfoKHR mmToAsDep = {
                VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR, nullptr, 0u, 1u, &mmToAsBarrier, 0u, nullptr, 0u, nullptr};
            vkd.cmdPipelineBarrier2(cmdBuffer, &mmToAsDep);
        }

        {
            const auto asBarrier      = makeMemoryBarrier2(VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                                                           VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                                                           VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                                                           VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                                                               VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
            VkDependencyInfoKHR asDep = {
                VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR, nullptr, 0u, 1u, &asBarrier, 0u, nullptr, 0u, nullptr};
            vkd.cmdPipelineBarrier2(cmdBuffer, &asDep);
        }

        opacityGeometryMicromap.micromap = *updatedMicromap;
        geometry->setOpacityMicromap(&opacityGeometryMicromap);

        blasSharedPtr->build(vkd, device, cmdBuffer, blasSharedPtr.get());
        opacityMicromapData = std::move(newOpacityMicromapData);
    }

    VkGeometryInstanceFlagsKHR instanceFlags = 0;

    if (m_params.testFlagMask & TEST_FLAG_BIT_FORCE_2_STATE_INSTANCE)
        instanceFlags |= VK_GEOMETRY_INSTANCE_FORCE_OPACITY_MICROMAP_2_STATE_EXT;
    if (m_params.testFlagMask & TEST_FLAG_BIT_FORCE_OPAQUE_INSTANCE)
        instanceFlags |= VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
    if (m_params.testFlagMask & TEST_FLAG_BIT_FORCE_NO_OPAQUE_INSTANCE)
        instanceFlags |= VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;
    if (m_params.testFlagMask & TEST_FLAG_BIT_DISABLE_OPACITY_MICROMAP_INSTANCE)
        instanceFlags |= VK_GEOMETRY_INSTANCE_DISABLE_OPACITY_MICROMAPS_EXT;

    topLevelAS->setInstanceCount(1);
    topLevelAS->addInstance(blasSharedPtr, identityMatrix3x4, 0, 0xFFu, 0u, instanceFlags);
    topLevelAS->createAndBuild(vkd, device, cmdBuffer, alloc, bufferProps);

    // One ray per subtriangle for this test
    uint32_t numRays = numSubtriangles;

    // SSBO buffer for origins.
    const auto originsBufferSize = static_cast<VkDeviceSize>(sizeof(tcu::Vec4) * numRays);
    const auto originsBufferInfo = makeBufferCreateInfo(originsBufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    BufferWithMemory originsBuffer(vkd, device, alloc, originsBufferInfo, MemoryRequirement::HostVisible);
    auto &originsBufferAlloc = originsBuffer.getAllocation();
    void *originsBufferData  = originsBufferAlloc.getHostPtr();

    std::vector<tcu::Vec4> origins;
    std::vector<uint32_t> expectedOutputModes;
    origins.reserve(numRays);
    expectedOutputModes.reserve(numRays);

    const auto micromapDataOffset = (m_params.nonZeroBase ? verifyTriangleMicromapBytes : 0u);

    // Fill in vector of expected outputs
    for (uint32_t index = 0; index < numRays; index++)
    {
        uint32_t state = uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_UNKNOWN_OPAQUE_EXT);

        if (!(m_params.testFlagMask & TEST_FLAG_BIT_DISABLE_OPACITY_MICROMAP_INSTANCE))
        {
            if (m_params.useSpecialIndex)
            {
                state = verifyMode;
            }
            else
            {
                if (verifyMode == 2)
                {
                    uint8_t byte = opacityMicromapData[index / 8 + micromapDataOffset];
                    state        = (byte >> (index % 8)) & 0x1;
                }
                else
                {
                    DE_ASSERT(verifyMode == 4);
                    uint8_t byte = opacityMicromapData[index / 4 + micromapDataOffset];
                    state        = (byte >> 2 * (index % 4)) & 0x3;
                }
                // Process in SPECIAL_INDEX number space
                state = ~state;
            }

            if (m_params.testFlagMask & (TEST_FLAG_BIT_FORCE_2_STATE_INSTANCE | TEST_FLAG_BIT_FORCE_2_STATE_RAY_FLAG))
            {
                if (state == uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_UNKNOWN_TRANSPARENT_EXT))
                    state = uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_TRANSPARENT_EXT);
                if (state == uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_UNKNOWN_OPAQUE_EXT))
                    state = uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_OPAQUE_EXT);
            }
        }

        const bool forceOpaqueRay        = (m_params.testFlagMask & TEST_FLAG_BIT_FORCE_OPAQUE_RAY_FLAG) != 0;
        const bool noOpaqueRay           = (m_params.testFlagMask & TEST_FLAG_BIT_NO_OPAQUE_RAY_FLAG) != 0;
        const bool forceOpaqueInstance   = (m_params.testFlagMask & TEST_FLAG_BIT_FORCE_OPAQUE_INSTANCE) != 0;
        const bool forceNoOpaqueInstance = (m_params.testFlagMask & TEST_FLAG_BIT_FORCE_NO_OPAQUE_INSTANCE) != 0;

        bool effectiveOpaque   = false;
        bool effectiveNoOpaque = false;

        if (forceOpaqueRay)
            effectiveOpaque = true;
        else if (noOpaqueRay)
            effectiveNoOpaque = true;
        else if (forceOpaqueInstance)
            effectiveOpaque = true;
        else if (forceNoOpaqueInstance)
            effectiveNoOpaque = true;

        const bool cullOpaque   = (m_params.testFlagMask & TEST_FLAG_BIT_CULL_OPAQUE_RAY_FLAG) != 0;
        const bool cullNoOpaque = (m_params.testFlagMask & TEST_FLAG_BIT_CULL_NO_OPAQUE_RAY_FLAG) != 0;
        const bool culled =
            (cullOpaque && !forceNoOpaqueInstance &&
             (forceOpaqueInstance || state == uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_OPAQUE_EXT))) ||
            (cullNoOpaque &&
             (forceNoOpaqueInstance ||
              (!forceOpaqueInstance && state != uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_OPAQUE_EXT))));

        if (state != uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_TRANSPARENT_EXT))
        {
            if (effectiveOpaque)
            {
                state = uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_OPAQUE_EXT);
            }
            else if (effectiveNoOpaque || state != uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_OPAQUE_EXT))
            {
                state = uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_UNKNOWN_OPAQUE_EXT);
            }
        }

        if (culled || state == uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_TRANSPARENT_EXT))
        {
            expectedOutputModes.push_back(0);
        }
        else if (state == uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_UNKNOWN_OPAQUE_EXT))
        {
            expectedOutputModes.push_back(1);
        }
        else if (state == uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_OPAQUE_EXT))
        {
            expectedOutputModes.push_back(2);
        }
        else
        {
            DE_ASSERT(false);
        }
    }

    for (uint32_t index = 0; index < numRays; index++)
    {
        tcu::Vec2 centroid = calcSubtriangleCentroid(index, m_params.subdivisionLevel);
        origins.push_back(tcu::Vec4(centroid.x(), centroid.y(), 1.0, 0.0));
    }

    const auto originsBufferSizeSz = static_cast<size_t>(originsBufferSize);
    std::memcpy(originsBufferData, origins.data(), originsBufferSizeSz);
    flushAlloc(vkd, device, originsBufferAlloc);

    // Storage buffer for output modes
    const auto outputModesBufferSize = static_cast<VkDeviceSize>(sizeof(uint32_t) * numRays);
    const auto outputModesBufferInfo = makeBufferCreateInfo(outputModesBufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    BufferWithMemory outputModesBuffer(vkd, device, alloc, outputModesBufferInfo, MemoryRequirement::HostVisible);
    auto &outputModesBufferAlloc = outputModesBuffer.getAllocation();
    void *outputModesBufferData  = outputModesBufferAlloc.getHostPtr();
    std::memset(outputModesBufferData, 0xFF, static_cast<size_t>(outputModesBufferSize));
    flushAlloc(vkd, device, outputModesBufferAlloc);

    // Descriptor set layout.
    DescriptorSetLayoutBuilder dsLayoutBuilder;
    dsLayoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, stages);
    dsLayoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, stages);
    dsLayoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, stages);
    const auto setLayout = dsLayoutBuilder.build(vkd, device);

    // Pipeline layout.
    const auto pipelineLayout = makePipelineLayout(vkd, device, setLayout.get());

    // Descriptor pool and set.
    DescriptorPoolBuilder poolBuilder;
    poolBuilder.addType(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR);
    poolBuilder.addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    poolBuilder.addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    const auto descriptorPool = poolBuilder.build(vkd, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
    const auto descriptorSet  = makeDescriptorSet(vkd, device, descriptorPool.get(), setLayout.get());

    // Update descriptor set.
    {
        const VkWriteDescriptorSetAccelerationStructureKHR accelDescInfo = {
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
            nullptr,
            1u,
            topLevelAS.get()->getPtr(),
        };
        const auto inStorageBufferInfo = makeDescriptorBufferInfo(originsBuffer.get(), 0ull, VK_WHOLE_SIZE);
        const auto storageBufferInfo   = makeDescriptorBufferInfo(outputModesBuffer.get(), 0ull, VK_WHOLE_SIZE);

        DescriptorSetUpdateBuilder updateBuilder;
        updateBuilder.writeSingle(descriptorSet.get(), DescriptorSetUpdateBuilder::Location::binding(0u),
                                  VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, &accelDescInfo);
        updateBuilder.writeSingle(descriptorSet.get(), DescriptorSetUpdateBuilder::Location::binding(1u),
                                  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &inStorageBufferInfo);
        updateBuilder.writeSingle(descriptorSet.get(), DescriptorSetUpdateBuilder::Location::binding(2u),
                                  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &storageBufferInfo);
        updateBuilder.update(vkd, device);
    }

    // Shader modules.
    auto rgenModule = createShaderModule(vkd, device, m_context.getBinaryCollection().get("rgen"), 0);
    auto missModule = createShaderModule(vkd, device, m_context.getBinaryCollection().get("miss"), 0);
    auto ahModule   = createShaderModule(vkd, device, m_context.getBinaryCollection().get("ah"), 0);
    auto chModule   = createShaderModule(vkd, device, m_context.getBinaryCollection().get("ch"), 0);

    // Get some ray tracing properties.
    uint32_t shaderGroupHandleSize    = 0u;
    uint32_t shaderGroupBaseAlignment = 1u;
    {
        const auto rayTracingPropertiesKHR = makeRayTracingProperties(vki, physDev);
        shaderGroupHandleSize              = rayTracingPropertiesKHR->getShaderGroupHandleSize();
        shaderGroupBaseAlignment           = rayTracingPropertiesKHR->getShaderGroupBaseAlignment();
    }

    // Create raytracing pipeline and shader binding tables.
    Move<VkPipeline> pipeline;
    de::MovePtr<BufferWithMemory> raygenSBT;
    de::MovePtr<BufferWithMemory> missSBT;
    de::MovePtr<BufferWithMemory> hitSBT;
    de::MovePtr<BufferWithMemory> callableSBT;

    auto raygenSBTRegion   = makeStridedDeviceAddressRegionKHR(0, 0, 0);
    auto missSBTRegion     = makeStridedDeviceAddressRegionKHR(0, 0, 0);
    auto hitSBTRegion      = makeStridedDeviceAddressRegionKHR(0, 0, 0);
    auto callableSBTRegion = makeStridedDeviceAddressRegionKHR(0, 0, 0);

    {
        const auto rayTracingPipeline = de::newMovePtr<RayTracingPipeline>();
        rayTracingPipeline->setCreateFlags(VK_PIPELINE_CREATE_RAY_TRACING_OPACITY_MICROMAP_BIT_EXT);
        rayTracingPipeline->addShader(VK_SHADER_STAGE_RAYGEN_BIT_KHR, rgenModule, 0);
        rayTracingPipeline->addShader(VK_SHADER_STAGE_MISS_BIT_KHR, missModule, 1);
        rayTracingPipeline->addShader(VK_SHADER_STAGE_ANY_HIT_BIT_KHR, ahModule, 2);
        rayTracingPipeline->addShader(VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, chModule, 2);

        pipeline = rayTracingPipeline->createPipeline(vkd, device, pipelineLayout.get());

        raygenSBT       = rayTracingPipeline->createShaderBindingTable(vkd, device, pipeline.get(), alloc,
                                                                       shaderGroupHandleSize, shaderGroupBaseAlignment, 0, 1);
        raygenSBTRegion = makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, raygenSBT->get(), 0),
                                                            shaderGroupHandleSize, shaderGroupHandleSize);

        missSBT       = rayTracingPipeline->createShaderBindingTable(vkd, device, pipeline.get(), alloc,
                                                                     shaderGroupHandleSize, shaderGroupBaseAlignment, 1, 1);
        missSBTRegion = makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, missSBT->get(), 0),
                                                          shaderGroupHandleSize, shaderGroupHandleSize);

        hitSBT = rayTracingPipeline->createShaderBindingTable(vkd, device, pipeline.get(), alloc, shaderGroupHandleSize,
                                                              shaderGroupBaseAlignment, 2, 1);
        hitSBTRegion = makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, hitSBT->get(), 0),
                                                         shaderGroupHandleSize, shaderGroupHandleSize);
    }

    // Trace rays.
    vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline.get());
    vkd.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipelineLayout.get(), 0u, 1u,
                              &descriptorSet.get(), 0u, nullptr);
    vkd.cmdTraceRaysKHR(cmdBuffer, &raygenSBTRegion, &missSBTRegion, &hitSBTRegion, &callableSBTRegion, numRays, 1u,
                        1u);

    // Barrier for the output buffer.
    const auto bufferBarrier = makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
    vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, VK_PIPELINE_STAGE_HOST_BIT, 0u, 1u,
                           &bufferBarrier, 0u, nullptr, 0u, nullptr);

    endCommandBuffer(vkd, cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, cmdBuffer);

    // Verify results.
    std::vector<uint32_t> outputData(expectedOutputModes.size());
    const auto outputModesBufferSizeSz = static_cast<size_t>(outputModesBufferSize);

    invalidateAlloc(vkd, device, outputModesBufferAlloc);
    DE_ASSERT(de::dataSize(outputData) == outputModesBufferSizeSz);
    std::memcpy(outputData.data(), outputModesBufferData, outputModesBufferSizeSz);

    bool fail = false;
    auto &log = m_context.getTestContext().getLog();

    const auto logValues = [&](uint32_t ref, uint32_t res, size_t idx)
    {
        std::ostringstream msg;
        msg << "Ray " << idx << ": expected " << ref << " and found " << res;
        log << tcu::TestLog::Message << msg.str() << tcu::TestLog::EndMessage;
    };

    for (size_t i = 0; i < outputData.size(); ++i)
    {
        const auto &outVal      = outputData[i];
        const auto &expectedVal = expectedOutputModes[i];

        if (outVal != expectedVal)
        {
            logValues(expectedVal, outVal, i);
            fail = true;
        }
    }

    if (fail)
        TCU_FAIL("Unexpected values found in output buffer; check log for details --");
    return tcu::TestStatus::pass("Pass");
}

struct ManyTrianglesParams
{
    uint32_t triangleCount;
    uint32_t mode; // 2 or 4 for number of states
    uint32_t subdivisionLevel;
    uint32_t seed;
};

class OpacityMicromapManyTrianglesCase : public TestCase
{
public:
    OpacityMicromapManyTrianglesCase(tcu::TestContext &testCtx, const std::string &name,
                                     const ManyTrianglesParams &params);
    virtual ~OpacityMicromapManyTrianglesCase(void)
    {
    }

    virtual void checkSupport(Context &context) const;
    virtual void initPrograms(vk::SourceCollections &programCollection) const;
    virtual TestInstance *createInstance(Context &context) const;

protected:
    ManyTrianglesParams m_params;
};

class OpacityMicromapManyTrianglesInstance : public TestInstance
{
public:
    OpacityMicromapManyTrianglesInstance(Context &context, const ManyTrianglesParams &params);
    virtual ~OpacityMicromapManyTrianglesInstance(void)
    {
    }

    virtual tcu::TestStatus iterate(void);

protected:
    ManyTrianglesParams m_params;
};

OpacityMicromapManyTrianglesCase::OpacityMicromapManyTrianglesCase(tcu::TestContext &testCtx, const std::string &name,
                                                                   const ManyTrianglesParams &params)
    : TestCase(testCtx, name)
    , m_params(params)
{
}

void OpacityMicromapManyTrianglesCase::checkSupport(Context &context) const
{
    context.requireDeviceFunctionality("VK_KHR_acceleration_structure");
    context.requireDeviceFunctionality("VK_KHR_ray_tracing_pipeline");
    context.requireDeviceFunctionality("VK_EXT_opacity_micromap");

    const VkPhysicalDeviceAccelerationStructureFeaturesKHR &accelerationStructureFeaturesKHR =
        context.getAccelerationStructureFeatures();
    if (accelerationStructureFeaturesKHR.accelerationStructure == false)
        TCU_THROW(TestError, "Requires VkPhysicalDeviceAccelerationStructureFeaturesKHR.accelerationStructure");

    const VkPhysicalDeviceOpacityMicromapFeaturesEXT &opacityMicromapFeaturesEXT =
        context.getOpacityMicromapFeaturesEXT();
    if (opacityMicromapFeaturesEXT.micromap == false)
        TCU_THROW(NotSupportedError, "Requires VkPhysicalDeviceOpacityMicromapFeaturesEXT.micromap");

    const VkPhysicalDeviceOpacityMicromapPropertiesEXT &opacityMicromapPropertiesEXT =
        context.getOpacityMicromapPropertiesEXT();

    switch (m_params.mode)
    {
    case 2:
        if (m_params.subdivisionLevel > opacityMicromapPropertiesEXT.maxOpacity2StateSubdivisionLevel)
            TCU_THROW(NotSupportedError, "Requires a higher supported 2 state subdivision level");
        break;
    case 4:
        if (m_params.subdivisionLevel > opacityMicromapPropertiesEXT.maxOpacity4StateSubdivisionLevel)
            TCU_THROW(NotSupportedError, "Requires a higher supported 4 state subdivision level");
        break;
    default:
        DE_ASSERT(false);
        break;
    }
}

void OpacityMicromapManyTrianglesCase::initPrograms(vk::SourceCollections &programCollection) const
{
    const vk::ShaderBuildOptions buildOptions(programCollection.usedVulkanVersion, vk::SPIRV_VERSION_1_4, 0u, true);

    std::map<std::string, std::string> params;
    params["DECLS"] = R"glsl(layout(set=0, binding=0) uniform accelerationStructureEXT topLevelAS;
layout(set=0, binding=1, std430) buffer RayOrigins {
  vec4 values[];
} origins;
layout(set=0, binding=2, std430) buffer OutputModes {
  uint values[];
} modes;)glsl";

    static const char *const rgen = R"glsl(#version 460 core
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_opacity_micromap : require

layout(location=0) rayPayloadEXT uint value;

${DECLS}

void main()
{
  const uint  cullMask  = 0xFF;
  const vec3  origin    = origins.values[gl_LaunchIDEXT.x].xyz;
  const vec3  direction = vec3(0.0, 0.0, -1.0);
  const float tMin      = 0.0;
  const float tMax      = 2.0;
  value                 = 0xFFFFFFFF;
  traceRayEXT(topLevelAS, gl_RayFlagsNoneEXT, cullMask, 0, 0, 0, origin, tMin, direction, tMax, 0);
  modes.values[gl_LaunchIDEXT.x] = value;
}
)glsl";

    static const char *const ah = R"glsl(#version 460 core
#extension GL_EXT_ray_tracing : require

${DECLS}

layout(location=0) rayPayloadInEXT uint value;

void main()
{
  value = 1;
  terminateRayEXT;
}
)glsl";

    static const char *const ch = R"glsl(#version 460 core
#extension GL_EXT_ray_tracing : require

${DECLS}

layout(location=0) rayPayloadInEXT uint value;

void main()
{
  if (value != 1) {
    value = 2;
  }
}
)glsl";

    static const char *const miss = R"glsl(#version 460 core
#extension GL_EXT_ray_tracing : require

${DECLS}

layout(location=0) rayPayloadInEXT uint value;

void main()
{
  value = 0;
}
)glsl";

    programCollection.glslSources.add("rgen")
        << glu::RaygenSource(updateRayTracingGLSL(tcu::StringTemplate(rgen).specialize(params))) << buildOptions;
    programCollection.glslSources.add("miss")
        << glu::MissSource(updateRayTracingGLSL(tcu::StringTemplate(miss).specialize(params))) << buildOptions;
    programCollection.glslSources.add("ah")
        << glu::AnyHitSource(updateRayTracingGLSL(tcu::StringTemplate(ah).specialize(params))) << buildOptions;
    programCollection.glslSources.add("ch")
        << glu::ClosestHitSource(updateRayTracingGLSL(tcu::StringTemplate(ch).specialize(params))) << buildOptions;
}

TestInstance *OpacityMicromapManyTrianglesCase::createInstance(Context &context) const
{
    return new OpacityMicromapManyTrianglesInstance(context, m_params);
}

OpacityMicromapManyTrianglesInstance::OpacityMicromapManyTrianglesInstance(Context &context,
                                                                           const ManyTrianglesParams &params)
    : TestInstance(context)
    , m_params(params)
{
}

tcu::TestStatus OpacityMicromapManyTrianglesInstance::iterate(void)
{
    const auto &vki    = m_context.getInstanceInterface();
    const auto physDev = m_context.getPhysicalDevice();
    const auto &vkd    = m_context.getDeviceInterface();
    const auto device  = m_context.getDevice();
    auto &alloc        = m_context.getDefaultAllocator();
    const auto qIndex  = m_context.getUniversalQueueFamilyIndex();
    const auto queue   = m_context.getUniversalQueue();
    const auto stages  = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR |
                        VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR;

    const auto cmdPool      = makeCommandPool(vkd, device, qIndex);
    const auto cmdBufferPtr = allocateCommandBuffer(vkd, device, cmdPool.get(), VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    const auto cmdBuffer    = cmdBufferPtr.get();

    beginCommandBuffer(vkd, cmdBuffer);

    auto topLevelAS    = makeTopLevelAccelerationStructure();
    auto bottomLevelAS = makeBottomLevelAccelerationStructure();

    const uint32_t triangleCount         = m_params.triangleCount;
    const uint32_t numSubtriangles       = levelToSubtriangles(m_params.subdivisionLevel);
    const uint32_t triangleMicromapBytes = (m_params.mode == 2) ? (numSubtriangles + 7) / 8 : (numSubtriangles + 3) / 4;
    const uint32_t opacityMicromapBytes  = triangleMicromapBytes * triangleCount;

    // One independent micromap triangle per geometry triangle, each with its own random opacity data.
    std::vector<uint8_t> opacityMicromapData;
    opacityMicromapData.reserve(opacityMicromapBytes);
    de::Random rnd(m_params.seed);
    while (opacityMicromapData.size() < opacityMicromapBytes)
        opacityMicromapData.push_back(rnd.getUint8());

    // Lay the micromap build input out as [triangle array][index buffer][opacity data], each 256-aligned.
    const auto align256                = [](uint32_t v) { return (v + 255u) & ~255u; };
    const uint32_t triangleArrayOffset = 0u;
    const uint32_t indexOffset         = align256(triangleCount * static_cast<uint32_t>(sizeof(VkMicromapTriangleEXT)));
    const uint32_t dataOffset = align256(indexOffset + triangleCount * static_cast<uint32_t>(sizeof(uint32_t)));

    VkMicromapUsageEXT mmUsage = {};
    mmUsage.count              = triangleCount;
    mmUsage.subdivisionLevel   = m_params.subdivisionLevel;
    mmUsage.format =
        m_params.mode == 2 ? VK_OPACITY_MICROMAP_FORMAT_2_STATE_EXT : VK_OPACITY_MICROMAP_FORMAT_4_STATE_EXT;

    const auto micromapDataBufferSize = static_cast<VkDeviceSize>(dataOffset + opacityMicromapBytes + 256u);
    const auto micromapDataBufferCreateInfo =
        makeBufferCreateInfo(micromapDataBufferSize, VK_BUFFER_USAGE_MICROMAP_BUILD_INPUT_READ_ONLY_BIT_EXT |
                                                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    BufferWithMemory micromapDataBuffer(vkd, device, alloc, micromapDataBufferCreateInfo,
                                        MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    auto &micromapDataBufferAlloc = micromapDataBuffer.getAllocation();
    void *micromapDataBufferData  = micromapDataBufferAlloc.getHostPtr();

    {
        uint8_t *data = static_cast<uint8_t *>(micromapDataBufferData);
        std::memset(data, 0, size_t(micromapDataBufferCreateInfo.size));

        DE_STATIC_ASSERT(sizeof(VkMicromapTriangleEXT) == 8);

        for (uint32_t i = 0u; i < triangleCount; ++i)
        {
            VkMicromapTriangleEXT *tri = reinterpret_cast<VkMicromapTriangleEXT *>(&data[triangleArrayOffset]) + i;
            tri->dataOffset            = triangleMicromapBytes * i;
            tri->subdivisionLevel      = uint16_t(mmUsage.subdivisionLevel);
            tri->format                = uint16_t(mmUsage.format);
        }

        for (uint32_t i = 0u; i < triangleCount; ++i)
            reinterpret_cast<uint32_t *>(&data[indexOffset])[i] = i;

        for (size_t i = 0; i < opacityMicromapData.size(); ++i)
            data[dataOffset + i] = opacityMicromapData[i];
    }

    // Build the micromap.
    VkMicromapBuildInfoEXT mmBuildInfo = {
        VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT,                // VkStructureType sType;
        nullptr,                                                  // const void* pNext;
        VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT,                    // VkMicromapTypeEXT type;
        0,                                                        // VkBuildMicromapFlagsEXT flags;
        VK_BUILD_MICROMAP_MODE_BUILD_EXT,                         // VkBuildMicromapModeEXT mode;
        VK_NULL_HANDLE,                                           // VkMicromapEXT dstMicromap;
        1,                                                        // uint32_t usageCountsCount;
        &mmUsage,                                                 // const VkMicromapUsageEXT* pUsageCounts;
        nullptr,                                                  // const VkMicromapUsageEXT* const* ppUsageCounts;
        makeDeviceOrHostAddressConstKHR(nullptr),                 // VkDeviceOrHostAddressConstKHR data;
        makeDeviceOrHostAddressKHR(nullptr),                      // VkDeviceOrHostAddressKHR scratchData;
        makeDeviceOrHostAddressConstKHR(nullptr),                 // VkDeviceOrHostAddressConstKHR triangleArray;
        static_cast<VkDeviceSize>(sizeof(VkMicromapTriangleEXT)), // VkDeviceSize triangleArrayStride;
    };

    VkMicromapBuildSizesInfoEXT sizeInfo = {
        VK_STRUCTURE_TYPE_MICROMAP_BUILD_SIZES_INFO_EXT, // VkStructureType sType;
        nullptr,                                         // const void* pNext;
        0,                                               // VkDeviceSize micromapSize;
        0,                                               // VkDeviceSize buildScratchSize;
        false,                                           // VkBool32 discardable;
    };

    vkd.getMicromapBuildSizesEXT(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &mmBuildInfo, &sizeInfo);

    const auto micromapBackingBufferCreateInfo = makeBufferCreateInfo(
        sizeInfo.micromapSize, VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    BufferWithMemory micromapBackingBuffer(vkd, device, alloc, micromapBackingBufferCreateInfo,
                                           MemoryRequirement::Local | MemoryRequirement::DeviceAddress);

    const auto micromapScratchBufferCreateInfo =
        makeBufferCreateInfo(sizeInfo.buildScratchSize,
                             VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    BufferWithMemory micromapScratchBuffer(vkd, device, alloc, micromapScratchBufferCreateInfo,
                                           MemoryRequirement::Local | MemoryRequirement::DeviceAddress);

    VkMicromapCreateInfoEXT maCreateInfo = {
        VK_STRUCTURE_TYPE_MICROMAP_CREATE_INFO_EXT, // VkStructureType sType;
        nullptr,                                    // const void* pNext;
        0,                                          // VkMicromapCreateFlagsEXT createFlags;
        micromapBackingBuffer.get(),                // VkBuffer buffer;
        0,                                          // VkDeviceSize offset;
        sizeInfo.micromapSize,                      // VkDeviceSize size;
        VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT,      // VkMicromapTypeEXT type;
        0ull                                        // VkDeviceAddress deviceAddress;
    };

    Move<VkMicromapEXT> micromap = vk::createMicromapEXT(vkd, device, &maCreateInfo);

    mmBuildInfo.dstMicromap = *micromap;
    mmBuildInfo.data        = makeDeviceOrHostAddressConstKHR(vkd, device, micromapDataBuffer.get(), dataOffset);
    mmBuildInfo.triangleArray =
        makeDeviceOrHostAddressConstKHR(vkd, device, micromapDataBuffer.get(), triangleArrayOffset);
    mmBuildInfo.scratchData = makeDeviceOrHostAddressKHR(vkd, device, micromapScratchBuffer.get(), 0);

    vkd.cmdBuildMicromapsEXT(cmdBuffer, 1, &mmBuildInfo);

    {
        const auto memoryBarrier = makeMemoryBarrier2(
            VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT, VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT,
            VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_MICROMAP_READ_BIT_EXT);
        VkDependencyInfoKHR dependencyInfo = {
            VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR, // VkStructureType sType;
            nullptr,                               // const void* pNext;
            0u,                                    // VkDependencyFlags dependencyFlags;
            1u,                                    // uint32_t memoryBarrierCount;
            &memoryBarrier,                        // const VkMemoryBarrier2KHR* pMemoryBarriers;
            0u,                                    // uint32_t bufferMemoryBarrierCount;
            nullptr,                               // const VkBufferMemoryBarrier2KHR* pBufferMemoryBarriers;
            0u,                                    // uint32_t imageMemoryBarrierCount;
            nullptr,                               // const VkImageMemoryBarrier2KHR* pImageMemoryBarriers;
        };

        vkd.cmdPipelineBarrier2(cmdBuffer, &dependencyInfo);
    }

    // Attach the micromap to the geometry; one index entry per geometry triangle (triangle t -> micromap triangle t).
    VkAccelerationStructureTrianglesOpacityMicromapEXT opacityGeometryMicromap = {
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_TRIANGLES_OPACITY_MICROMAP_EXT, //VkStructureType sType;
        nullptr,                                                                 //void* pNext;
        VK_INDEX_TYPE_UINT32,                                                    //VkIndexType indexType;
        makeDeviceOrHostAddressConstKHR(vkd, device, micromapDataBuffer.get(),
                                        indexOffset), //VkDeviceOrHostAddressConstKHR indexBuffer;
        static_cast<VkDeviceSize>(sizeof(uint32_t)),  //VkDeviceSize indexStride;
        0u,                                           //uint32_t baseTriangle;
        1u,                                           //uint32_t usageCountsCount;
        &mmUsage,                                     //const VkMicromapUsageEXT* pUsageCounts;
        nullptr,                                      //const VkMicromapUsageEXT* const* ppUsageCounts;
        *micromap                                     //VkMicromapEXT micromap;
    };

    // A grid of independent, non-overlapping triangles, one per micromap triangle.
    uint32_t gridDim = 1u;
    while (gridDim * gridDim < triangleCount)
        ++gridDim;

    const float triSize = 0.5f;
    std::vector<tcu::Vec3> vertices;
    vertices.reserve(triangleCount * 3u);
    for (uint32_t t = 0u; t < triangleCount; ++t)
    {
        const float bx = float(t % gridDim);
        const float by = float(t / gridDim);
        vertices.push_back(tcu::Vec3(bx, by, 0.0f));
        vertices.push_back(tcu::Vec3(bx + triSize, by, 0.0f));
        vertices.push_back(tcu::Vec3(bx, by + triSize, 0.0f));
    }

    AccelerationStructBufferProperties bufferProps;
    bufferProps.props.residency = ResourceResidency::TRADITIONAL;

    bottomLevelAS->addGeometry(vertices, true /*is triangles*/, 0 /*flags*/, &opacityGeometryMicromap);
    bottomLevelAS->createAndBuild(vkd, device, cmdBuffer, alloc, bufferProps);
    de::SharedPtr<BottomLevelAccelerationStructure> blasSharedPtr(bottomLevelAS.release());

    topLevelAS->setInstanceCount(1);
    topLevelAS->addInstance(blasSharedPtr, identityMatrix3x4, 0, 0xFFu, 0u, 0);
    topLevelAS->createAndBuild(vkd, device, cmdBuffer, alloc, bufferProps);

    // One ray per subtriangle of every triangle.
    const uint32_t numRays = triangleCount * numSubtriangles;

    std::vector<tcu::Vec4> origins;
    std::vector<uint32_t> expectedOutputModes;
    origins.reserve(numRays);
    expectedOutputModes.reserve(numRays);

    for (uint32_t t = 0u; t < triangleCount; ++t)
    {
        const float bx                  = float(t % gridDim);
        const float by                  = float(t / gridDim);
        const uint32_t triangleDataBase = t * triangleMicromapBytes;

        for (uint32_t s = 0u; s < numSubtriangles; ++s)
        {
            uint32_t state;
            if (m_params.mode == 2)
            {
                const uint8_t byte = opacityMicromapData[triangleDataBase + s / 8];
                state              = (byte >> (s % 8)) & 0x1;
            }
            else
            {
                const uint8_t byte = opacityMicromapData[triangleDataBase + s / 4];
                state              = (byte >> (2 * (s % 4))) & 0x3;
            }
            // Map the raw value through the special-index number space (no ray/instance flags here):
            // transparent -> miss (0), opaque -> closest-hit (2), unknown -> any-hit (1).
            state = ~state;

            uint32_t expected;
            if (state == uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_TRANSPARENT_EXT))
                expected = 0;
            else if (state == uint32_t(VK_OPACITY_MICROMAP_SPECIAL_INDEX_FULLY_OPAQUE_EXT))
                expected = 2;
            else
                expected = 1;
            expectedOutputModes.push_back(expected);

            const tcu::Vec2 centroid = calcSubtriangleCentroid(s, m_params.subdivisionLevel);
            origins.push_back(tcu::Vec4(bx + triSize * centroid.x(), by + triSize * centroid.y(), 1.0f, 0.0f));
        }
    }

    // SSBO buffer for origins.
    const auto originsBufferSize = static_cast<VkDeviceSize>(sizeof(tcu::Vec4) * numRays);
    const auto originsBufferInfo = makeBufferCreateInfo(originsBufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    BufferWithMemory originsBuffer(vkd, device, alloc, originsBufferInfo, MemoryRequirement::HostVisible);
    auto &originsBufferAlloc = originsBuffer.getAllocation();
    void *originsBufferData  = originsBufferAlloc.getHostPtr();

    std::memcpy(originsBufferData, origins.data(), static_cast<size_t>(originsBufferSize));
    flushAlloc(vkd, device, originsBufferAlloc);

    // Storage buffer for output modes.
    const auto outputModesBufferSize = static_cast<VkDeviceSize>(sizeof(uint32_t) * numRays);
    const auto outputModesBufferInfo = makeBufferCreateInfo(outputModesBufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    BufferWithMemory outputModesBuffer(vkd, device, alloc, outputModesBufferInfo, MemoryRequirement::HostVisible);
    auto &outputModesBufferAlloc = outputModesBuffer.getAllocation();
    void *outputModesBufferData  = outputModesBufferAlloc.getHostPtr();
    std::memset(outputModesBufferData, 0xFF, static_cast<size_t>(outputModesBufferSize));
    flushAlloc(vkd, device, outputModesBufferAlloc);

    // Descriptor set layout.
    DescriptorSetLayoutBuilder dsLayoutBuilder;
    dsLayoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, stages);
    dsLayoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, stages);
    dsLayoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, stages);
    const auto setLayout = dsLayoutBuilder.build(vkd, device);

    const auto pipelineLayout = makePipelineLayout(vkd, device, setLayout.get());

    DescriptorPoolBuilder poolBuilder;
    poolBuilder.addType(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR);
    poolBuilder.addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    poolBuilder.addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    const auto descriptorPool = poolBuilder.build(vkd, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
    const auto descriptorSet  = makeDescriptorSet(vkd, device, descriptorPool.get(), setLayout.get());

    {
        const VkWriteDescriptorSetAccelerationStructureKHR accelDescInfo = {
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
            nullptr,
            1u,
            topLevelAS.get()->getPtr(),
        };
        const auto inStorageBufferInfo = makeDescriptorBufferInfo(originsBuffer.get(), 0ull, VK_WHOLE_SIZE);
        const auto storageBufferInfo   = makeDescriptorBufferInfo(outputModesBuffer.get(), 0ull, VK_WHOLE_SIZE);

        DescriptorSetUpdateBuilder updateBuilder;
        updateBuilder.writeSingle(descriptorSet.get(), DescriptorSetUpdateBuilder::Location::binding(0u),
                                  VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, &accelDescInfo);
        updateBuilder.writeSingle(descriptorSet.get(), DescriptorSetUpdateBuilder::Location::binding(1u),
                                  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &inStorageBufferInfo);
        updateBuilder.writeSingle(descriptorSet.get(), DescriptorSetUpdateBuilder::Location::binding(2u),
                                  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &storageBufferInfo);
        updateBuilder.update(vkd, device);
    }

    auto rgenModule = createShaderModule(vkd, device, m_context.getBinaryCollection().get("rgen"), 0);
    auto missModule = createShaderModule(vkd, device, m_context.getBinaryCollection().get("miss"), 0);
    auto ahModule   = createShaderModule(vkd, device, m_context.getBinaryCollection().get("ah"), 0);
    auto chModule   = createShaderModule(vkd, device, m_context.getBinaryCollection().get("ch"), 0);

    uint32_t shaderGroupHandleSize    = 0u;
    uint32_t shaderGroupBaseAlignment = 1u;
    {
        const auto rayTracingPropertiesKHR = makeRayTracingProperties(vki, physDev);
        shaderGroupHandleSize              = rayTracingPropertiesKHR->getShaderGroupHandleSize();
        shaderGroupBaseAlignment           = rayTracingPropertiesKHR->getShaderGroupBaseAlignment();
    }

    Move<VkPipeline> pipeline;
    de::MovePtr<BufferWithMemory> raygenSBT;
    de::MovePtr<BufferWithMemory> missSBT;
    de::MovePtr<BufferWithMemory> hitSBT;

    auto raygenSBTRegion   = makeStridedDeviceAddressRegionKHR(0, 0, 0);
    auto missSBTRegion     = makeStridedDeviceAddressRegionKHR(0, 0, 0);
    auto hitSBTRegion      = makeStridedDeviceAddressRegionKHR(0, 0, 0);
    auto callableSBTRegion = makeStridedDeviceAddressRegionKHR(0, 0, 0);

    {
        const auto rayTracingPipeline = de::newMovePtr<RayTracingPipeline>();
        rayTracingPipeline->setCreateFlags(VK_PIPELINE_CREATE_RAY_TRACING_OPACITY_MICROMAP_BIT_EXT);
        rayTracingPipeline->addShader(VK_SHADER_STAGE_RAYGEN_BIT_KHR, rgenModule, 0);
        rayTracingPipeline->addShader(VK_SHADER_STAGE_MISS_BIT_KHR, missModule, 1);
        rayTracingPipeline->addShader(VK_SHADER_STAGE_ANY_HIT_BIT_KHR, ahModule, 2);
        rayTracingPipeline->addShader(VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, chModule, 2);

        pipeline = rayTracingPipeline->createPipeline(vkd, device, pipelineLayout.get());

        raygenSBT       = rayTracingPipeline->createShaderBindingTable(vkd, device, pipeline.get(), alloc,
                                                                       shaderGroupHandleSize, shaderGroupBaseAlignment, 0, 1);
        raygenSBTRegion = makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, raygenSBT->get(), 0),
                                                            shaderGroupHandleSize, shaderGroupHandleSize);

        missSBT       = rayTracingPipeline->createShaderBindingTable(vkd, device, pipeline.get(), alloc,
                                                                     shaderGroupHandleSize, shaderGroupBaseAlignment, 1, 1);
        missSBTRegion = makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, missSBT->get(), 0),
                                                          shaderGroupHandleSize, shaderGroupHandleSize);

        hitSBT = rayTracingPipeline->createShaderBindingTable(vkd, device, pipeline.get(), alloc, shaderGroupHandleSize,
                                                              shaderGroupBaseAlignment, 2, 1);
        hitSBTRegion = makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, hitSBT->get(), 0),
                                                         shaderGroupHandleSize, shaderGroupHandleSize);
    }

    vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline.get());
    vkd.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipelineLayout.get(), 0u, 1u,
                              &descriptorSet.get(), 0u, nullptr);
    vkd.cmdTraceRaysKHR(cmdBuffer, &raygenSBTRegion, &missSBTRegion, &hitSBTRegion, &callableSBTRegion, numRays, 1u,
                        1u);

    const auto bufferBarrier = makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
    vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, VK_PIPELINE_STAGE_HOST_BIT, 0u, 1u,
                           &bufferBarrier, 0u, nullptr, 0u, nullptr);

    endCommandBuffer(vkd, cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, cmdBuffer);

    std::vector<uint32_t> outputData(expectedOutputModes.size());
    const auto outputModesBufferSizeSz = static_cast<size_t>(outputModesBufferSize);

    invalidateAlloc(vkd, device, outputModesBufferAlloc);
    DE_ASSERT(de::dataSize(outputData) == outputModesBufferSizeSz);
    std::memcpy(outputData.data(), outputModesBufferData, outputModesBufferSizeSz);

    bool fail = false;
    auto &log = m_context.getTestContext().getLog();

    for (size_t i = 0; i < outputData.size(); ++i)
    {
        if (outputData[i] != expectedOutputModes[i])
        {
            std::ostringstream msg;
            msg << "Ray " << i << ": expected " << expectedOutputModes[i] << " and found " << outputData[i];
            log << tcu::TestLog::Message << msg.str() << tcu::TestLog::EndMessage;
            fail = true;
        }
    }

    if (fail)
        TCU_FAIL("Unexpected values found in output buffer; check log for details --");
    return tcu::TestStatus::pass("Pass");
}

} // namespace

constexpr uint32_t kMaxSubdivisionLevel = 15;

// Minimal coverage for the EXT-only micromap query pool types. Build a micromap, query its
// compacted / serialization size with vkCmdWriteMicromapsPropertiesEXT, and verify a plausible
// (non-zero) size is returned. This exercises the vkCreateQueryPool path for
// VK_QUERY_TYPE_MICROMAP_{COMPACTED,SERIALIZATION}_SIZE_EXT and the write command that consumes such a
// pool. The end-to-end serialize/compact workflows are
// only complete under VK_KHR_opacity_micromap and are covered by the KHR opacity micromap tests.
struct MicromapQueryParams
{
    VkQueryType queryType;
    bool allowCompaction;
};

class MicromapQueryInstance : public TestInstance
{
public:
    MicromapQueryInstance(Context &context, const MicromapQueryParams &params) : TestInstance(context), m_params(params)
    {
    }
    virtual ~MicromapQueryInstance(void)
    {
    }

    virtual tcu::TestStatus iterate(void);

protected:
    MicromapQueryParams m_params;
};

class MicromapQueryCase : public TestCase
{
public:
    MicromapQueryCase(tcu::TestContext &testCtx, const std::string &name, const MicromapQueryParams &params)
        : TestCase(testCtx, name)
        , m_params(params)
    {
    }
    virtual ~MicromapQueryCase(void)
    {
    }

    virtual void checkSupport(Context &context) const;
    virtual TestInstance *createInstance(Context &context) const
    {
        return new MicromapQueryInstance(context, m_params);
    }

protected:
    MicromapQueryParams m_params;
};

void MicromapQueryCase::checkSupport(Context &context) const
{
    context.requireDeviceFunctionality("VK_KHR_acceleration_structure");
    context.requireDeviceFunctionality("VK_EXT_opacity_micromap");

    const VkPhysicalDeviceAccelerationStructureFeaturesKHR &accelerationStructureFeaturesKHR =
        context.getAccelerationStructureFeatures();
    if (accelerationStructureFeaturesKHR.accelerationStructure == false)
        TCU_THROW(NotSupportedError, "Requires VkPhysicalDeviceAccelerationStructureFeaturesKHR.accelerationStructure");

    const VkPhysicalDeviceOpacityMicromapFeaturesEXT &opacityMicromapFeaturesEXT =
        context.getOpacityMicromapFeaturesEXT();
    if (opacityMicromapFeaturesEXT.micromap == false)
        TCU_THROW(NotSupportedError, "Requires VkPhysicalDeviceOpacityMicromapFeaturesEXT.micromap");
}

tcu::TestStatus MicromapQueryInstance::iterate(void)
{
    const auto &vkd   = m_context.getDeviceInterface();
    const auto device = m_context.getDevice();
    auto &alloc       = m_context.getDefaultAllocator();
    const auto qIndex = m_context.getUniversalQueueFamilyIndex();
    const auto queue  = m_context.getUniversalQueue();

    const auto cmdPool      = makeCommandPool(vkd, device, qIndex);
    const auto cmdBufferPtr = allocateCommandBuffer(vkd, device, cmdPool.get(), VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    const auto cmdBuffer    = cmdBufferPtr.get();

    beginCommandBuffer(vkd, cmdBuffer);

    // Build a minimal single-triangle, 2-state, subdivision-level-0 opacity micromap.
    const uint32_t triangleCount         = 1u;
    const uint32_t numSubtriangles       = levelToSubtriangles(0u);
    const uint32_t triangleMicromapBytes = (numSubtriangles + 7u) / 8u;
    const uint32_t opacityMicromapBytes  = triangleMicromapBytes * triangleCount;

    const int TriangleOffset = 0;
    const int DataOffset     = 512;

    const auto micromapDataBufferSize = static_cast<VkDeviceSize>(1024 + opacityMicromapBytes);
    const auto micromapDataBufferCreateInfo =
        makeBufferCreateInfo(micromapDataBufferSize, VK_BUFFER_USAGE_MICROMAP_BUILD_INPUT_READ_ONLY_BIT_EXT |
                                                         VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    BufferWithMemory micromapDataBuffer(vkd, device, alloc, micromapDataBufferCreateInfo,
                                        MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    void *micromapDataBufferData = micromapDataBuffer.getAllocation().getHostPtr();

    VkMicromapUsageEXT mmUsage = {};
    mmUsage.count              = triangleCount;
    mmUsage.subdivisionLevel   = 0u;
    mmUsage.format             = VK_OPACITY_MICROMAP_FORMAT_2_STATE_EXT;

    {
        uint8_t *data = static_cast<uint8_t *>(micromapDataBufferData);
        std::memset(data, 0, size_t(micromapDataBufferSize));

        DE_STATIC_ASSERT(sizeof(VkMicromapTriangleEXT) == 8);
        VkMicromapTriangleEXT *tri = reinterpret_cast<VkMicromapTriangleEXT *>(&data[TriangleOffset]);
        tri->dataOffset            = 0u;
        tri->subdivisionLevel      = uint16_t(mmUsage.subdivisionLevel);
        tri->format                = uint16_t(mmUsage.format);
    }

    VkBuildMicromapFlagsEXT buildFlags = 0u;
    if (m_params.allowCompaction)
        buildFlags |= VK_BUILD_MICROMAP_ALLOW_COMPACTION_BIT_EXT;

    VkMicromapBuildInfoEXT mmBuildInfo = {
        VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT,
        nullptr,
        VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT,
        buildFlags,
        VK_BUILD_MICROMAP_MODE_BUILD_EXT,
        VK_NULL_HANDLE,
        1u,
        &mmUsage,
        nullptr,
        makeDeviceOrHostAddressConstKHR(nullptr),
        makeDeviceOrHostAddressKHR(nullptr),
        makeDeviceOrHostAddressConstKHR(nullptr),
        static_cast<VkDeviceSize>(sizeof(VkMicromapTriangleEXT)),
    };

    VkMicromapBuildSizesInfoEXT sizeInfo = {
        VK_STRUCTURE_TYPE_MICROMAP_BUILD_SIZES_INFO_EXT, nullptr, 0, 0, false,
    };
    vkd.getMicromapBuildSizesEXT(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &mmBuildInfo, &sizeInfo);

    const auto micromapBackingBufferCreateInfo = makeBufferCreateInfo(
        sizeInfo.micromapSize, VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    BufferWithMemory micromapBackingBuffer(vkd, device, alloc, micromapBackingBufferCreateInfo,
                                           MemoryRequirement::Local | MemoryRequirement::DeviceAddress);

    const auto micromapScratchBufferCreateInfo =
        makeBufferCreateInfo(sizeInfo.buildScratchSize,
                             VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    BufferWithMemory micromapScratchBuffer(vkd, device, alloc, micromapScratchBufferCreateInfo,
                                           MemoryRequirement::Local | MemoryRequirement::DeviceAddress);

    VkMicromapCreateInfoEXT maCreateInfo = {
        VK_STRUCTURE_TYPE_MICROMAP_CREATE_INFO_EXT, nullptr, 0, micromapBackingBuffer.get(), 0, sizeInfo.micromapSize,
        VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT,      0ull,
    };
    Move<VkMicromapEXT> micromap = vk::createMicromapEXT(vkd, device, &maCreateInfo);

    mmBuildInfo.dstMicromap   = *micromap;
    mmBuildInfo.data          = makeDeviceOrHostAddressConstKHR(vkd, device, micromapDataBuffer.get(), DataOffset);
    mmBuildInfo.triangleArray = makeDeviceOrHostAddressConstKHR(vkd, device, micromapDataBuffer.get(), TriangleOffset);
    mmBuildInfo.scratchData   = makeDeviceOrHostAddressKHR(vkd, device, micromapScratchBuffer.get(), 0);

    vkd.cmdBuildMicromapsEXT(cmdBuffer, 1u, &mmBuildInfo);

    // Make the built micromap available to the property write command.
    {
        // vkCmdWriteMicromapsPropertiesEXT reads the source micromaps in the
        // VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT stage, so the destination scope must cover that
        // stage (unlike the acceleration-structure-build consumers elsewhere in this file).
        VkMemoryBarrier2 memoryBarrier = {
            VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,         nullptr,
            VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT, VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT,
            VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT, VK_ACCESS_2_MICROMAP_READ_BIT_EXT};
        VkDependencyInfoKHR dependencyInfo = {
            VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR, nullptr, 0u, 1u, &memoryBarrier, 0u, nullptr, 0u, nullptr,
        };
        vkd.cmdPipelineBarrier2(cmdBuffer, &dependencyInfo);
    }

    // Create the EXT micromap query pool and write the requested size property into it.
    const VkQueryPoolCreateInfo queryPoolCreateInfo = {
        VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, nullptr, 0u, m_params.queryType, 1u, 0u,
    };
    const Unique<VkQueryPool> queryPool(createQueryPool(vkd, device, &queryPoolCreateInfo));

    vkd.cmdResetQueryPool(cmdBuffer, *queryPool, 0u, 1u);

    const VkMicromapEXT micromapHandle = *micromap;
    vkd.cmdWriteMicromapsPropertiesEXT(cmdBuffer, 1u, &micromapHandle, m_params.queryType, *queryPool, 0u);

    endCommandBuffer(vkd, cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, cmdBuffer);

    VkDeviceSize resultSize = 0u;
    VK_CHECK(vkd.getQueryPoolResults(device, *queryPool, 0u, 1u, sizeof(resultSize), &resultSize, sizeof(resultSize),
                                     VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));

    // Only a plausible, non-zero size is guaranteed. The spec does not require the compacted size to
    // be smaller than the (conservative) build allocation, so no upper bound is checked.
    if (resultSize == 0u)
        return tcu::TestStatus::fail("Query returned a zero size");

    return tcu::TestStatus::pass("Pass");
}

tcu::TestCaseGroup *createOpacityMicromapTests(tcu::TestContext &testCtx)
{
    // Test acceleration structures using opacity micromap with ray pipelines
    de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "ext"));

    uint32_t seed = 1614343620u;

    const struct
    {
        bool useSpecialIndex;
        std::string name;
    } specialIndexUse[] = {
        {false, "map_value"},
        {true, "special_index"},
    };

    for (uint32_t testFlagMask = 0; testFlagMask < TEST_FLAG_BIT_LAST; testFlagMask++)
    {
        // Skip mutually exclusive flag combinations
        const bool hasConflictingInstanceFlags = (testFlagMask & TEST_FLAG_BIT_FORCE_OPAQUE_INSTANCE) &&
                                                 (testFlagMask & TEST_FLAG_BIT_FORCE_NO_OPAQUE_INSTANCE);

        const uint32_t opacityRayFlagCount = ((testFlagMask & TEST_FLAG_BIT_FORCE_OPAQUE_RAY_FLAG) ? 1 : 0) +
                                             ((testFlagMask & TEST_FLAG_BIT_NO_OPAQUE_RAY_FLAG) ? 1 : 0) +
                                             ((testFlagMask & TEST_FLAG_BIT_CULL_OPAQUE_RAY_FLAG) ? 1 : 0) +
                                             ((testFlagMask & TEST_FLAG_BIT_CULL_NO_OPAQUE_RAY_FLAG) ? 1 : 0);

        // At most one of gl_RayFlagsOpaqueEXT, gl_RayFlagsNoOpaqueEXT,
        // gl_RayFlagsCullOpaqueEXT, or gl_RayFlagsCullNoOpaqueEXT can be set
        const bool hasConflictingOpacityRayFlags = opacityRayFlagCount > 1;

        if (hasConflictingInstanceFlags || hasConflictingOpacityRayFlags)
            continue;

        std::string maskName = "";

        for (uint32_t bit = 0; bit < testFlagBitNames.size(); bit++)
        {
            if (testFlagMask & (1 << bit))
            {
                if (maskName != "")
                    maskName += "_";
                maskName += testFlagBitNames[bit];
            }
        }
        if (maskName == "")
            maskName = "no_flags";

        de::MovePtr<tcu::TestCaseGroup> testFlagGroup(
            new tcu::TestCaseGroup(group->getTestContext(), maskName.c_str()));

        for (size_t specialIndexNdx = 0; specialIndexNdx < DE_LENGTH_OF_ARRAY(specialIndexUse); ++specialIndexNdx)
        {
            de::MovePtr<tcu::TestCaseGroup> specialGroup(
                new tcu::TestCaseGroup(testFlagGroup->getTestContext(), specialIndexUse[specialIndexNdx].name.c_str()));

            if (specialIndexUse[specialIndexNdx].useSpecialIndex)
            {
                for (uint32_t specialIndex = 0; specialIndex < 4; specialIndex++)
                {
                    TestParams testParams{
                        specialIndexUse[specialIndexNdx].useSpecialIndex,
                        false,
                        false,
                        testFlagMask,
                        0,
                        ~specialIndex,
                        seed++,
                        VK_INDEX_TYPE_UINT32,
                        false,
                    };

                    std::stringstream css;
                    css << specialIndex;
                    const auto testName = css.str();

                    specialGroup->addChild(new OpacityMicromapCase(testCtx, testName, testParams));
                }
                testFlagGroup->addChild(specialGroup.release());
            }
            else
            {
                struct
                {
                    uint32_t mode;
                    std::string name;
                } modes[] = {{2, "2"}, {4, "4"}};
                for (uint32_t modeNdx = 0; modeNdx < DE_LENGTH_OF_ARRAY(modes); ++modeNdx)
                {
                    de::MovePtr<tcu::TestCaseGroup> modeGroup(
                        new tcu::TestCaseGroup(testFlagGroup->getTestContext(), modes[modeNdx].name.c_str()));

                    for (uint32_t level = 0; level <= kMaxSubdivisionLevel; level++)
                    {
                        TestParams testParams{
                            specialIndexUse[specialIndexNdx].useSpecialIndex,
                            false,
                            false,
                            testFlagMask,
                            level,
                            modes[modeNdx].mode,
                            seed++,
                            VK_INDEX_TYPE_UINT32,
                            false,
                        };

                        std::stringstream css;
                        css << "level_" << level;
                        const auto testName = css.str();

                        modeGroup->addChild(new OpacityMicromapCase(testCtx, testName, testParams));

                        if (testFlagMask == 0u)
                        {
                            testParams.nonZeroBase = true;
                            const auto variantName = testName + "_non_zero_base";
                            modeGroup->addChild(new OpacityMicromapCase(testCtx, variantName, testParams));
                        }
                    }
                    specialGroup->addChild(modeGroup.release());
                }
                testFlagGroup->addChild(specialGroup.release());
            }
        }

        // VK_NULL_HANDLE micromap handle
        {
            de::MovePtr<tcu::TestCaseGroup> nullHandleGroup(
                new tcu::TestCaseGroup(testFlagGroup->getTestContext(), "null_handle"));

            for (uint32_t specialIndex = 0; specialIndex < 4; specialIndex++)
            {
                TestParams testParams{
                    true, false, true, testFlagMask, 0, ~specialIndex, seed++, VK_INDEX_TYPE_UINT32, false,
                };

                std::stringstream css;
                css << specialIndex;
                const auto testName = css.str();

                nullHandleGroup->addChild(new OpacityMicromapCase(testCtx, testName, testParams));
            }
            testFlagGroup->addChild(nullHandleGroup.release());
        }

        group->addChild(testFlagGroup.release());
    }

    // Multiple-triangle coverage (ISSUE_5818): a triangle count > 64^2 exercises multi-triangle build paths.
    {
        de::MovePtr<tcu::TestCaseGroup> manyTrianglesGroup(
            new tcu::TestCaseGroup(group->getTestContext(), "many_triangles"));

        const uint32_t triangleCount = 65u * 65u; // 4225 > 64^2

        const struct
        {
            uint32_t mode;
            std::string name;
        } modes[] = {{2, "2_state"}, {4, "4_state"}};

        const struct
        {
            uint32_t level;
            std::string suffix;
        } levels[] = {{0u, ""}, {2u, "_subdivision"}};

        for (size_t modeNdx = 0; modeNdx < DE_LENGTH_OF_ARRAY(modes); ++modeNdx)
            for (size_t levelNdx = 0; levelNdx < DE_LENGTH_OF_ARRAY(levels); ++levelNdx)
            {
                const ManyTrianglesParams params{triangleCount, modes[modeNdx].mode, levels[levelNdx].level, seed++};
                const auto testName = modes[modeNdx].name + levels[levelNdx].suffix;
                manyTrianglesGroup->addChild(new OpacityMicromapManyTrianglesCase(testCtx, testName, params));
            }

        group->addChild(manyTrianglesGroup.release());
    }

    // Micromap query pool size queries.
    {
        de::MovePtr<tcu::TestCaseGroup> queryGroup(new tcu::TestCaseGroup(group->getTestContext(), "query"));
        queryGroup->addChild(new MicromapQueryCase(
            testCtx, "compacted_size", MicromapQueryParams{VK_QUERY_TYPE_MICROMAP_COMPACTED_SIZE_EXT, true}));
        queryGroup->addChild(new MicromapQueryCase(
            testCtx, "serialization_size", MicromapQueryParams{VK_QUERY_TYPE_MICROMAP_SERIALIZATION_SIZE_EXT, false}));
        group->addChild(queryGroup.release());
        // special_index variant
        {
            de::MovePtr<tcu::TestCaseGroup> indexTypeGroup(new tcu::TestCaseGroup(testCtx, "index_type"));

            const struct
            {
                VkIndexType indexType;
                const char *name;
            } indexTypes[] = {
                {VK_INDEX_TYPE_UINT16, "uint16"},
            };

            const struct
            {
                uint32_t mode;
                std::string name;
            } modes[] = {{2, "2"}, {4, "4"}};

            for (const auto &itype : indexTypes)
            {
                de::MovePtr<tcu::TestCaseGroup> itypeGroup(new tcu::TestCaseGroup(testCtx, itype.name));

                // map_value variant
                de::MovePtr<tcu::TestCaseGroup> mapValueGroup(new tcu::TestCaseGroup(testCtx, "map_value"));
                for (const auto &mode : modes)
                {
                    de::MovePtr<tcu::TestCaseGroup> modeGroup(new tcu::TestCaseGroup(testCtx, mode.name.c_str()));
                    for (uint32_t level = 0; level <= kMaxSubdivisionLevel; level++)
                    {
                        TestParams testParams{
                            false, false, false, 0u, level, mode.mode, seed++, itype.indexType, false,
                        };
                        std::ostringstream css;
                        css << "level_" << level;
                        modeGroup->addChild(new OpacityMicromapCase(testCtx, css.str(), testParams));
                    }
                    mapValueGroup->addChild(modeGroup.release());
                }
                itypeGroup->addChild(mapValueGroup.release());

                de::MovePtr<tcu::TestCaseGroup> specialGroup(new tcu::TestCaseGroup(testCtx, "special_index"));
                for (uint32_t specialIndex = 0; specialIndex < 4; specialIndex++)
                {
                    TestParams testParams{
                        true, false, false, 0u, 0u, ~specialIndex, seed++, itype.indexType, false,
                    };
                    std::ostringstream css;
                    css << specialIndex;
                    specialGroup->addChild(new OpacityMicromapCase(testCtx, css.str(), testParams));
                }
                itypeGroup->addChild(specialGroup.release());

                indexTypeGroup->addChild(itypeGroup.release());
            }

            group->addChild(indexTypeGroup.release());
        }

        // update variant
        {
            de::MovePtr<tcu::TestCaseGroup> updateGroup(new tcu::TestCaseGroup(testCtx, "update"));

            const struct
            {
                uint32_t mode;
                std::string name;
            } modes[] = {{2, "2"}, {4, "4"}};

            const uint32_t levels[] = {0u, 1u, kMaxSubdivisionLevel};

            const struct
            {
                VkBuildAccelerationStructureFlagsKHR updateFlags;
                const char *name;
            } updateKinds[] = {
                {VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_OPACITY_MICROMAP_UPDATE_BIT_EXT, "micromap_update"},
                {VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_OPACITY_MICROMAP_DATA_UPDATE_BIT_EXT, "micromap_data_update"},
            };

            for (const auto &kind : updateKinds)
            {
                de::MovePtr<tcu::TestCaseGroup> umGroup(new tcu::TestCaseGroup(testCtx, kind.name));
                for (const auto &mode : modes)
                {
                    de::MovePtr<tcu::TestCaseGroup> modeGroup(new tcu::TestCaseGroup(testCtx, mode.name.c_str()));
                    for (const auto level : levels)
                    {
                        TestParams testParams{
                            false, false, false, 0u, level, mode.mode, seed++, VK_INDEX_TYPE_UINT32, kind.updateFlags,
                        };
                        std::ostringstream css;
                        css << "level_" << level;
                        modeGroup->addChild(new OpacityMicromapCase(testCtx, css.str(), testParams));
                    }
                    umGroup->addChild(modeGroup.release());
                }
                updateGroup->addChild(umGroup.release());
            }

            group->addChild(updateGroup.release());
        }
    }

    return group.release();
}

} // namespace RayTracing
} // namespace vkt
