/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2020 The Khronos Group Inc.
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
 * \brief Ray Tracing Acceleration Structures tests
 *//*--------------------------------------------------------------------*/

#include "vktRayTracingAccelerationStructuresTests.hpp"
#include "vktRayTracingAccelerationStructuresTestsModels.hpp"

#include "vkDefs.hpp"
#include "deClock.h"
#include "deRandom.h"

#include "vktTestCase.hpp"
#include "vktTestGroupUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkBarrierUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkImageWithMemory.hpp"
#include "vkTypeUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkRayTracingUtil.hpp"
#include "tcuVectorUtil.hpp"
#include "tcuTexture.hpp"
#include "tcuTestLog.hpp"
#include "tcuImageCompare.hpp"
#include "tcuFloat.hpp"
#include "tcuSurface.hpp"
#include "deModularCounter.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <set>
#include <map>
#include <memory>
#include <string>
#include <limits>
#include <iostream>
#include <cstring>
#include <vector>

namespace vkt
{
namespace RayTracing
{
namespace
{
using namespace vk;
using namespace vkt;
using namespace tcu;

static const VkFlags ALL_RAY_TRACING_STAGES = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR |
                                              VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR |
                                              VK_SHADER_STAGE_INTERSECTION_BIT_KHR | VK_SHADER_STAGE_CALLABLE_BIT_KHR;

enum class BottomTestType
{
    TRIANGLES = 0,
    AABBS     = 1,
};

enum class TopTestType
{
    IDENTICAL_INSTANCES,
    DIFFERENT_INSTANCES,
    UPDATED_INSTANCES,
    MIX_INSTANCES,
};

enum OperationTarget
{
    OT_NONE,
    OT_TOP_ACCELERATION,
    OT_BOTTOM_ACCELERATION
};

enum OperationType
{
    OP_NONE,
    OP_COPY,
    OP_COMPACT,
    OP_SERIALIZE,
    OP_UPDATE,
    OP_UPDATE_IN_PLACE,
    OP_UPDATE_UNINITIALIZED
};

enum class InstanceCullFlags
{
    NONE,
    CULL_DISABLE,
    COUNTERCLOCKWISE,
    ALL,
};

enum class EmptyAccelerationStructureCase
{
    NOT_EMPTY            = 0,
    INACTIVE_TRIANGLES   = 1,
    INACTIVE_INSTANCES   = 2,
    NO_GEOMETRIES_BOTTOM = 3, // geometryCount zero when building.
    NO_PRIMITIVES_BOTTOM = 4, // primitiveCount zero when building.
    NO_PRIMITIVES_TOP    = 5, // primitiveCount zero when building.
};

enum class InstanceCustomIndexCase
{
    NONE         = 0,
    CLOSEST_HIT  = 1,
    ANY_HIT      = 2,
    INTERSECTION = 3,
};

enum class UpdateCase
{
    NONE,
    VERTICES,
    INDICES,
    TRANSFORM,
    GEOMETRY_TRANSFORM,
    DEGENERATE,
};

enum class ComplexGeometryModel
{
    NONE = 0,
    ICOSPHERE,
    TERRAIN,
    TORUSKNOT,
    TRIANGLESOUP,
};

static const uint32_t RTAS_DEFAULT_SIZE = 8u;

// Chosen to have the most significant bit set to 1 when represented using 24 bits.
// This will make sure the instance custom index will not be sign-extended by mistake.
constexpr uint32_t INSTANCE_CUSTOM_INDEX_BASE = 0x807f00u;

struct TestParams;

class TestConfiguration
{
public:
    virtual ~TestConfiguration()
    {
    }

    virtual std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> initBottomAccelerationStructures(
        Context &context, TestParams &testParams) = 0;
    virtual de::MovePtr<TopLevelAccelerationStructure> initTopAccelerationStructure(
        Context &context, TestParams &testParams,
        std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> &bottomLevelAccelerationStructures) = 0;
    virtual void initRayTracingShaders(de::MovePtr<RayTracingPipeline> &rayTracingPipeline, Context &context,
                                       TestParams &testParams)                                           = 0;
    virtual void initShaderBindingTables(de::MovePtr<RayTracingPipeline> &rayTracingPipeline, Context &context,
                                         TestParams &testParams, VkPipeline pipeline, uint32_t shaderGroupHandleSize,
                                         uint32_t shaderGroupBaseAlignment,
                                         de::MovePtr<BufferWithMemory> &raygenShaderBindingTable,
                                         de::MovePtr<BufferWithMemory> &hitShaderBindingTable,
                                         de::MovePtr<BufferWithMemory> &missShaderBindingTable)          = 0;
    virtual bool verifyImage(BufferWithMemory *resultBuffer, Context &context, TestParams &testParams)   = 0;
    virtual VkFormat getResultImageFormat()                                                              = 0;
    virtual size_t getResultImageFormatSize()                                                            = 0;
    virtual VkClearValue getClearValue()                                                                 = 0;
};

struct TestParams
{
    vk::VkAccelerationStructureBuildTypeKHR buildType; // are we making AS on CPU or GPU
    VkFormat vertexFormat;
    bool padVertices;
    bool minAlign;
    VkIndexType indexType;
    BottomTestType bottomTestType; // what kind of geometry is stored in bottom AS
    InstanceCullFlags cullFlags;   // Flags for instances, if needed.
    bool bottomUsesAOP;            // does bottom AS use arrays, or arrays of pointers
    bool bottomGeneric;            // Bottom created as generic AS type.
    bool bottomUnboundedCreation;  // Bottom created with unbounded buffer memory.
    TopTestType topTestType;   // If instances are identical then bottom geometries must have different vertices/aabbs
    bool topUsesAOP;           // does top AS use arrays, or arrays of pointers
    bool topGeneric;           // Top created as generic AS type.
    bool topUnboundedCreation; // Top created with unbounded buffer memory.
    VkBuildAccelerationStructureFlagsKHR buildFlags;
    OperationTarget operationTarget;
    OperationType operationType;
    uint32_t width;
    uint32_t height;
    de::SharedPtr<TestConfiguration> testConfiguration;
    uint32_t workerThreadsCount;
    EmptyAccelerationStructureCase emptyASCase;
    InstanceCustomIndexCase instanceCustomIndexCase;
    bool useDeviceAddressCommands;
    bool useCullMask;
    uint32_t cullMask;
    UpdateCase updateCase;
    ResourceResidency resResidency; // Resource residency for acceleration buffer
    ComplexGeometryModel complexGeometryModel;
};

uint32_t getShaderGroupSize(const InstanceInterface &vki, const VkPhysicalDevice physicalDevice)
{
    de::MovePtr<RayTracingProperties> rayTracingPropertiesKHR;

    rayTracingPropertiesKHR = makeRayTracingProperties(vki, physicalDevice);
    return rayTracingPropertiesKHR->getShaderGroupHandleSize();
}

uint32_t getShaderGroupBaseAlignment(const InstanceInterface &vki, const VkPhysicalDevice physicalDevice)
{
    de::MovePtr<RayTracingProperties> rayTracingPropertiesKHR;

    rayTracingPropertiesKHR = makeRayTracingProperties(vki, physicalDevice);
    return rayTracingPropertiesKHR->getShaderGroupBaseAlignment();
}

VkImageCreateInfo makeImageCreateInfo(uint32_t width, uint32_t height, VkFormat format)
{
    const VkImageCreateInfo imageCreateInfo = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                             // const void* pNext;
        (VkImageCreateFlags)0u,              // VkImageCreateFlags flags;
        VK_IMAGE_TYPE_2D,                    // VkImageType imageType;
        format,                              // VkFormat format;
        makeExtent3D(width, height, 1u),     // VkExtent3D extent;
        1u,                                  // uint32_t mipLevels;
        1u,                                  // uint32_t arrayLayers;
        VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits samples;
        VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling tiling;
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT, // VkImageUsageFlags usage;
        VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode sharingMode;
        0u,                                  // uint32_t queueFamilyIndexCount;
        nullptr,                             // const uint32_t* pQueueFamilyIndices;
        VK_IMAGE_LAYOUT_UNDEFINED            // VkImageLayout initialLayout;
    };

    return imageCreateInfo;
}

Move<VkQueryPool> makeQueryPool(const DeviceInterface &vk, const VkDevice device, const VkQueryType queryType,
                                uint32_t queryCount)
{
    const VkQueryPoolCreateInfo queryPoolCreateInfo = {
        VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, // sType
        nullptr,                                  // pNext
        (VkQueryPoolCreateFlags)0,                // flags
        queryType,                                // queryType
        queryCount,                               // queryCount
        0u,                                       // pipelineStatistics
    };
    return createQueryPool(vk, device, &queryPoolCreateInfo);
}

VkGeometryInstanceFlagsKHR getCullFlags(InstanceCullFlags flags)
{
    VkGeometryInstanceFlagsKHR cullFlags = 0u;

    if (flags == InstanceCullFlags::CULL_DISABLE || flags == InstanceCullFlags::ALL)
        cullFlags |= VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;

    if (flags == InstanceCullFlags::COUNTERCLOCKWISE || flags == InstanceCullFlags::ALL)
        cullFlags |= VK_GEOMETRY_INSTANCE_TRIANGLE_FRONT_COUNTERCLOCKWISE_BIT_KHR;

    return cullFlags;
}

static uint32_t getMisalignBytes(VkFormat vertexFormat)
{
    uint32_t minAlign = ~0U;

    switch (vertexFormat)
    {
    case VK_FORMAT_R8G8_SNORM:
    case VK_FORMAT_R8G8B8_SNORM:
    case VK_FORMAT_R8G8B8A8_SNORM:
        minAlign = 1U;
        break;
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R16G16_SNORM:
    case VK_FORMAT_R16G16B16A16_SNORM:
        minAlign = 2U;
        break;
    case VK_FORMAT_R32G32_SFLOAT:
    case VK_FORMAT_R32G32B32_SFLOAT:
    case VK_FORMAT_R16G16B16_SNORM:
    case VK_FORMAT_R16G16B16_SFLOAT:
    case VK_FORMAT_R32G32B32A32_SFLOAT:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
        minAlign = 4U;
        break;
    case VK_FORMAT_R64G64_SFLOAT:
    case VK_FORMAT_R64G64B64_SFLOAT:
    case VK_FORMAT_R64G64B64A64_SFLOAT:
        minAlign = 8U;
        break;
    default:
        DE_ASSERT(false); // Unhandled format
        break;
    }

    return minAlign;
}

struct ComplexModelData
{
    const float *vertices;
    uint32_t numTriangles;
    uint32_t numVertices;
};

static ComplexModelData getComplexModelData(ComplexGeometryModel model)
{
    switch (model)
    {
    case ComplexGeometryModel::ICOSPHERE:
        return {vkt::RayTracing::icosphere::kVertices, vkt::RayTracing::icosphere::kNumTriangles,
                vkt::RayTracing::icosphere::kNumVertices};
    case ComplexGeometryModel::TERRAIN:
        return {vkt::RayTracing::terrain::kVertices, vkt::RayTracing::terrain::kNumTriangles,
                vkt::RayTracing::terrain::kNumVertices};
    case ComplexGeometryModel::TORUSKNOT:
        return {vkt::RayTracing::torusknot::kVertices, vkt::RayTracing::torusknot::kNumTriangles,
                vkt::RayTracing::torusknot::kNumVertices};
    case ComplexGeometryModel::TRIANGLESOUP:
        return {vkt::RayTracing::trianglesoup::kVertices, vkt::RayTracing::trianglesoup::kNumTriangles,
                vkt::RayTracing::trianglesoup::kNumVertices};
    default:
        DE_ASSERT(false);
        return {};
    }
}

class CheckerboardConfiguration : public TestConfiguration
{
public:
    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> initBottomAccelerationStructures(
        Context &context, TestParams &testParams) override;
    de::MovePtr<TopLevelAccelerationStructure> initTopAccelerationStructure(
        Context &context, TestParams &testParams,
        std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> &bottomLevelAccelerationStructures) override;
    void initRayTracingShaders(de::MovePtr<RayTracingPipeline> &rayTracingPipeline, Context &context,
                               TestParams &testParams) override;
    void initShaderBindingTables(de::MovePtr<RayTracingPipeline> &rayTracingPipeline, Context &context,
                                 TestParams &testParams, VkPipeline pipeline, uint32_t shaderGroupHandleSize,
                                 uint32_t shaderGroupBaseAlignment,
                                 de::MovePtr<BufferWithMemory> &raygenShaderBindingTable,
                                 de::MovePtr<BufferWithMemory> &hitShaderBindingTable,
                                 de::MovePtr<BufferWithMemory> &missShaderBindingTable) override;
    bool verifyImage(BufferWithMemory *resultBuffer, Context &context, TestParams &testParams) override;
    VkFormat getResultImageFormat() override;
    size_t getResultImageFormatSize() override;
    VkClearValue getClearValue() override;
};

std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> CheckerboardConfiguration::
    initBottomAccelerationStructures(Context &context, TestParams &testParams)
{
    DE_UNREF(context);

    // Cull flags can only be used with triangles.
    DE_ASSERT(testParams.cullFlags == InstanceCullFlags::NONE ||
              testParams.bottomTestType == BottomTestType::TRIANGLES);

    // Checkerboard configuration does not support empty geometry tests.
    DE_ASSERT(testParams.emptyASCase == EmptyAccelerationStructureCase::NOT_EMPTY);

    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> result;

    const auto instanceFlags = getCullFlags(testParams.cullFlags);

    tcu::Vec3 v0(0.0, 1.0, 0.0);
    tcu::Vec3 v1(0.0, 0.0, 0.0);
    tcu::Vec3 v2(1.0, 1.0, 0.0);
    tcu::Vec3 v3(1.0, 0.0, 0.0);

    if (testParams.topTestType == TopTestType::DIFFERENT_INSTANCES)
    {
        de::MovePtr<BottomLevelAccelerationStructure> bottomLevelAccelerationStructure =
            makeBottomLevelAccelerationStructure();
        bottomLevelAccelerationStructure->setGeometryCount(1u);
        de::SharedPtr<RaytracedGeometryBase> geometry;
        if (testParams.bottomTestType == BottomTestType::TRIANGLES)
        {
            uint32_t minAlign = 0;

            if (testParams.minAlign)
            {
                minAlign = getMisalignBytes(testParams.vertexFormat);
            }

            geometry = makeRaytracedGeometry(VK_GEOMETRY_TYPE_TRIANGLES_KHR, testParams.vertexFormat,
                                             testParams.indexType, testParams.padVertices, minAlign);
            if (testParams.indexType == VK_INDEX_TYPE_NONE_KHR)
            {
                if (instanceFlags == 0u)
                {
                    geometry->addVertex(v0);
                    geometry->addVertex(v1);
                    geometry->addVertex(v2);
                    geometry->addVertex(v2);
                    geometry->addVertex(v1);
                    geometry->addVertex(v3);
                }
                else // Counterclockwise so the flags will be needed for the geometry to be visible.
                {
                    geometry->addVertex(v2);
                    geometry->addVertex(v1);
                    geometry->addVertex(v0);
                    geometry->addVertex(v3);
                    geometry->addVertex(v1);
                    geometry->addVertex(v2);
                }
            }
            else // m_data.indexType != VK_INDEX_TYPE_NONE_KHR
            {
                geometry->addVertex(v0);
                geometry->addVertex(v1);
                geometry->addVertex(v2);
                geometry->addVertex(v3);

                if (instanceFlags == 0u)
                {
                    geometry->addIndex(0);
                    geometry->addIndex(1);
                    geometry->addIndex(2);
                    geometry->addIndex(2);
                    geometry->addIndex(1);
                    geometry->addIndex(3);
                }
                else // Counterclockwise so the flags will be needed for the geometry to be visible.
                {
                    geometry->addIndex(2);
                    geometry->addIndex(1);
                    geometry->addIndex(0);
                    geometry->addIndex(3);
                    geometry->addIndex(1);
                    geometry->addIndex(2);
                }
            }
        }
        else // m_data.bottomTestType == BTT_AABBS
        {
            geometry = makeRaytracedGeometry(VK_GEOMETRY_TYPE_AABBS_KHR, testParams.vertexFormat, testParams.indexType,
                                             testParams.padVertices);

            if (!testParams.padVertices)
            {
                // Single AABB.
                geometry->addVertex(tcu::Vec3(0.0f, 0.0f, -0.1f));
                geometry->addVertex(tcu::Vec3(1.0f, 1.0f, 0.1f));
            }
            else
            {
                // Multiple AABBs covering the same space.
                geometry->addVertex(tcu::Vec3(0.0f, 0.0f, -0.1f));
                geometry->addVertex(tcu::Vec3(0.5f, 0.5f, 0.1f));

                geometry->addVertex(tcu::Vec3(0.5f, 0.5f, -0.1f));
                geometry->addVertex(tcu::Vec3(1.0f, 1.0f, 0.1f));

                geometry->addVertex(tcu::Vec3(0.0f, 0.5f, -0.1f));
                geometry->addVertex(tcu::Vec3(0.5f, 1.0f, 0.1f));

                geometry->addVertex(tcu::Vec3(0.5f, 0.0f, -0.1f));
                geometry->addVertex(tcu::Vec3(1.0f, 0.5f, 0.1f));
            }
        }

        bottomLevelAccelerationStructure->addGeometry(geometry);
        bottomLevelAccelerationStructure->setUseDeviceAddressCommands(testParams.useDeviceAddressCommands);

        if (testParams.instanceCustomIndexCase == InstanceCustomIndexCase::ANY_HIT)
            geometry->setGeometryFlags(VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR);

        result.push_back(de::SharedPtr<BottomLevelAccelerationStructure>(bottomLevelAccelerationStructure.release()));
    }
    else // m_data.topTestType == TTT_IDENTICAL_INSTANCES
    {
        // triangle and aabb tests use geometries/aabbs with different vertex positions and the same identity matrix in each instance data
        for (uint32_t y = 0; y < testParams.height; ++y)
            for (uint32_t x = 0; x < testParams.width; ++x)
            {
                // let's build a chessboard of geometries
                if (((x + y) % 2) == 0)
                    continue;
                tcu::Vec3 xyz((float)x, (float)y, 0.0f);

                de::MovePtr<BottomLevelAccelerationStructure> bottomLevelAccelerationStructure =
                    makeBottomLevelAccelerationStructure();
                bottomLevelAccelerationStructure->setGeometryCount(1u);

                de::SharedPtr<RaytracedGeometryBase> geometry;
                if (testParams.bottomTestType == BottomTestType::TRIANGLES)
                {
                    geometry = makeRaytracedGeometry(VK_GEOMETRY_TYPE_TRIANGLES_KHR, testParams.vertexFormat,
                                                     testParams.indexType, testParams.padVertices);
                    if (testParams.indexType == VK_INDEX_TYPE_NONE_KHR)
                    {
                        if (instanceFlags == 0u)
                        {
                            geometry->addVertex(xyz + v0);
                            geometry->addVertex(xyz + v1);
                            geometry->addVertex(xyz + v2);
                            geometry->addVertex(xyz + v2);
                            geometry->addVertex(xyz + v1);
                            geometry->addVertex(xyz + v3);
                        }
                        else // Counterclockwise so the flags will be needed for the geometry to be visible.
                        {
                            geometry->addVertex(xyz + v2);
                            geometry->addVertex(xyz + v1);
                            geometry->addVertex(xyz + v0);
                            geometry->addVertex(xyz + v3);
                            geometry->addVertex(xyz + v1);
                            geometry->addVertex(xyz + v2);
                        }
                    }
                    else
                    {
                        geometry->addVertex(xyz + v0);
                        geometry->addVertex(xyz + v1);
                        geometry->addVertex(xyz + v2);
                        geometry->addVertex(xyz + v3);

                        if (instanceFlags == 0u)
                        {
                            geometry->addIndex(0);
                            geometry->addIndex(1);
                            geometry->addIndex(2);
                            geometry->addIndex(2);
                            geometry->addIndex(1);
                            geometry->addIndex(3);
                        }
                        else // Counterclockwise so the flags will be needed for the geometry to be visible.
                        {
                            geometry->addIndex(2);
                            geometry->addIndex(1);
                            geometry->addIndex(0);
                            geometry->addIndex(3);
                            geometry->addIndex(1);
                            geometry->addIndex(2);
                        }
                    }
                }
                else // testParams.bottomTestType == BTT_AABBS
                {
                    geometry = makeRaytracedGeometry(VK_GEOMETRY_TYPE_AABBS_KHR, testParams.vertexFormat,
                                                     testParams.indexType, testParams.padVertices);

                    if (!testParams.padVertices)
                    {
                        // Single AABB.
                        geometry->addVertex(xyz + tcu::Vec3(0.0f, 0.0f, -0.1f));
                        geometry->addVertex(xyz + tcu::Vec3(1.0f, 1.0f, 0.1f));
                    }
                    else
                    {
                        // Multiple AABBs covering the same space.
                        geometry->addVertex(xyz + tcu::Vec3(0.0f, 0.0f, -0.1f));
                        geometry->addVertex(xyz + tcu::Vec3(0.5f, 0.5f, 0.1f));

                        geometry->addVertex(xyz + tcu::Vec3(0.5f, 0.5f, -0.1f));
                        geometry->addVertex(xyz + tcu::Vec3(1.0f, 1.0f, 0.1f));

                        geometry->addVertex(xyz + tcu::Vec3(0.0f, 0.5f, -0.1f));
                        geometry->addVertex(xyz + tcu::Vec3(0.5f, 1.0f, 0.1f));

                        geometry->addVertex(xyz + tcu::Vec3(0.5f, 0.0f, -0.1f));
                        geometry->addVertex(xyz + tcu::Vec3(1.0f, 0.5f, 0.1f));
                    }
                }

                bottomLevelAccelerationStructure->addGeometry(geometry);
                bottomLevelAccelerationStructure->setUseDeviceAddressCommands(testParams.useDeviceAddressCommands);

                if (testParams.instanceCustomIndexCase == InstanceCustomIndexCase::ANY_HIT)
                    geometry->setGeometryFlags(VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR);

                result.push_back(
                    de::SharedPtr<BottomLevelAccelerationStructure>(bottomLevelAccelerationStructure.release()));
            }
    }

    return result;
}

de::MovePtr<TopLevelAccelerationStructure> CheckerboardConfiguration::initTopAccelerationStructure(
    Context &context, TestParams &testParams,
    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> &bottomLevelAccelerationStructures)
{
    // Checkerboard configuration does not support empty geometry tests.
    DE_ASSERT(testParams.emptyASCase == EmptyAccelerationStructureCase::NOT_EMPTY);

    DE_UNREF(context);

    const auto instanceCount = testParams.width * testParams.height / 2u;
    const auto instanceFlags = getCullFlags(testParams.cullFlags);

    de::MovePtr<TopLevelAccelerationStructure> result = makeTopLevelAccelerationStructure();
    result->setInstanceCount(instanceCount);
    result->setUseDeviceAddressCommands(testParams.useDeviceAddressCommands);

    if (testParams.topTestType == TopTestType::DIFFERENT_INSTANCES)
    {

        for (uint32_t y = 0; y < testParams.height; ++y)
            for (uint32_t x = 0; x < testParams.width; ++x)
            {
                if (((x + y) % 2) == 0)
                    continue;
                const VkTransformMatrixKHR transformMatrixKHR = {{
                    //  float matrix[3][4];
                    {1.0f, 0.0f, 0.0f, (float)x},
                    {0.0f, 1.0f, 0.0f, (float)y},
                    {0.0f, 0.0f, 1.0f, 0.0f},
                }};
                const uint32_t instanceCustomIndex =
                    ((testParams.instanceCustomIndexCase != InstanceCustomIndexCase::NONE) ?
                         (INSTANCE_CUSTOM_INDEX_BASE + x + y) :
                         0u);
                result->addInstance(bottomLevelAccelerationStructures[0], transformMatrixKHR, instanceCustomIndex,
                                    0xFFu, 0u, instanceFlags);
            }
    }
    else // testParams.topTestType == TTT_IDENTICAL_INSTANCES
    {
        uint32_t currentInstanceIndex = 0;

        for (uint32_t y = 0; y < testParams.height; ++y)
            for (uint32_t x = 0; x < testParams.width; ++x)
            {
                if (((x + y) % 2) == 0)
                    continue;
                const uint32_t instanceCustomIndex =
                    ((testParams.instanceCustomIndexCase != InstanceCustomIndexCase::NONE) ?
                         (INSTANCE_CUSTOM_INDEX_BASE + x + y) :
                         0u);

                if (testParams.useCullMask)
                {
                    result->addInstance(bottomLevelAccelerationStructures[currentInstanceIndex++], identityMatrix3x4,
                                        instanceCustomIndex, testParams.cullMask, 0u, instanceFlags);
                }
                else
                {
                    result->addInstance(bottomLevelAccelerationStructures[currentInstanceIndex++], identityMatrix3x4,
                                        instanceCustomIndex, 0xFFu, 0u, instanceFlags);
                }
            }
    }

    return result;
}

void CheckerboardConfiguration::initRayTracingShaders(de::MovePtr<RayTracingPipeline> &rayTracingPipeline,
                                                      Context &context, TestParams &testParams)
{
    DE_UNREF(testParams);
    const DeviceInterface &vkd = context.getDeviceInterface();
    const VkDevice device      = context.getDevice();

    const bool useAnyHit      = (testParams.instanceCustomIndexCase == InstanceCustomIndexCase::ANY_HIT);
    const auto hitShaderStage = (useAnyHit ? VK_SHADER_STAGE_ANY_HIT_BIT_KHR : VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR);
    const auto hitShaderName  = (useAnyHit ? "ahit" : "chit");

    rayTracingPipeline->addShader(VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                                  createShaderModule(vkd, device, context.getBinaryCollection().get("rgen"), 0), 0);
    rayTracingPipeline->addShader(
        hitShaderStage, createShaderModule(vkd, device, context.getBinaryCollection().get(hitShaderName), 0), 1);
    rayTracingPipeline->addShader(
        hitShaderStage, createShaderModule(vkd, device, context.getBinaryCollection().get(hitShaderName), 0), 2);
    if (testParams.bottomTestType == BottomTestType::AABBS)
        rayTracingPipeline->addShader(VK_SHADER_STAGE_INTERSECTION_BIT_KHR,
                                      createShaderModule(vkd, device, context.getBinaryCollection().get("isect"), 0),
                                      2);
    rayTracingPipeline->addShader(VK_SHADER_STAGE_MISS_BIT_KHR,
                                  createShaderModule(vkd, device, context.getBinaryCollection().get("miss"), 0), 3);
}

void CheckerboardConfiguration::initShaderBindingTables(de::MovePtr<RayTracingPipeline> &rayTracingPipeline,
                                                        Context &context, TestParams &testParams, VkPipeline pipeline,
                                                        uint32_t shaderGroupHandleSize,
                                                        uint32_t shaderGroupBaseAlignment,
                                                        de::MovePtr<BufferWithMemory> &raygenShaderBindingTable,
                                                        de::MovePtr<BufferWithMemory> &hitShaderBindingTable,
                                                        de::MovePtr<BufferWithMemory> &missShaderBindingTable)
{
    const DeviceInterface &vkd = context.getDeviceInterface();
    const VkDevice device      = context.getDevice();
    Allocator &allocator       = context.getDefaultAllocator();

    raygenShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
        vkd, device, pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 0, 1);
    if (testParams.bottomTestType == BottomTestType::AABBS)
        hitShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
            vkd, device, pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 2, 1);
    else // testParams.bottomTestType == BTT_TRIANGLES
        hitShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
            vkd, device, pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 1, 1);
    missShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
        vkd, device, pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 3, 1);
}

uint32_t bitfieldReverse(uint32_t num)
{
    uint32_t reverse_num = 0;
    uint32_t i;
    for (i = 0; i < 32; i++)
    {
        if ((num & (1 << i)))
            reverse_num |= 1 << ((32 - 1) - i);
    }
    return reverse_num;
}

bool CheckerboardConfiguration::verifyImage(BufferWithMemory *resultBuffer, Context &context, TestParams &testParams)
{
    // Checkerboard configuration does not support empty geometry tests.
    DE_ASSERT(testParams.emptyASCase == EmptyAccelerationStructureCase::NOT_EMPTY);

    DE_UNREF(context);
    const auto *bufferPtr = (int32_t *)resultBuffer->getAllocation().getHostPtr();
    uint32_t pos          = 0;
    uint32_t failures     = 0;

    // verify results - each test case should generate checkerboard pattern
    for (uint32_t y = 0; y < testParams.height; ++y)
        for (uint32_t x = 0; x < testParams.width; ++x)
        {
            // The hit value should match the shader code.
            if (testParams.useCullMask)
            {
                const int32_t hitValue = testParams.cullMask & 0x000000FFu; // only 8 last bits are used by the cullMask
                const int32_t expectedResult =
                    ((x + y) % 2) ? hitValue : bitfieldReverse(testParams.cullMask & 0x000000FFu);

                if (bufferPtr[pos] != expectedResult)
                    failures++;
            }
            else
            {
                const int32_t hitValue       = ((testParams.instanceCustomIndexCase != InstanceCustomIndexCase::NONE) ?
                                                    static_cast<int32_t>(INSTANCE_CUSTOM_INDEX_BASE + x + y) :
                                                    2);
                const int32_t expectedResult = ((x + y) % 2) ? hitValue : 1;

                if (bufferPtr[pos] != expectedResult)
                    failures++;
            }

            ++pos;
        }
    return failures == 0;
}

VkFormat CheckerboardConfiguration::getResultImageFormat()
{
    return VK_FORMAT_R32_SINT;
}

size_t CheckerboardConfiguration::getResultImageFormatSize()
{
    return sizeof(uint32_t);
}

VkClearValue CheckerboardConfiguration::getClearValue()
{
    return makeClearValueColorU32(0xFF, 0u, 0u, 0u);
}

class SingleTriangleConfiguration : public TestConfiguration
{
public:
    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> initBottomAccelerationStructures(
        Context &context, TestParams &testParams) override;
    de::MovePtr<TopLevelAccelerationStructure> initTopAccelerationStructure(
        Context &context, TestParams &testParams,
        std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> &bottomLevelAccelerationStructures) override;
    void initRayTracingShaders(de::MovePtr<RayTracingPipeline> &rayTracingPipeline, Context &context,
                               TestParams &testParams) override;
    void initShaderBindingTables(de::MovePtr<RayTracingPipeline> &rayTracingPipeline, Context &context,
                                 TestParams &testParams, VkPipeline pipeline, uint32_t shaderGroupHandleSize,
                                 uint32_t shaderGroupBaseAlignment,
                                 de::MovePtr<BufferWithMemory> &raygenShaderBindingTable,
                                 de::MovePtr<BufferWithMemory> &hitShaderBindingTable,
                                 de::MovePtr<BufferWithMemory> &missShaderBindingTable) override;
    bool verifyImage(BufferWithMemory *resultBuffer, Context &context, TestParams &testParams) override;
    VkFormat getResultImageFormat() override;
    size_t getResultImageFormatSize() override;
    VkClearValue getClearValue() override;

    // well, actually we have 2 triangles, but we ignore the first one ( see raygen shader for this configuration )
    const std::vector<tcu::Vec3> vertices = {
        tcu::Vec3(0.0f, 0.0f, -0.1f), tcu::Vec3(-0.1f, 0.0f, 0.0f), tcu::Vec3(0.0f, -0.1f, 0.0f),
        tcu::Vec3(0.0f, 0.0f, 0.0f),  tcu::Vec3(0.5f, 0.0f, -0.5f), tcu::Vec3(0.0f, 0.5f, -0.5f),
    };

    const std::vector<uint32_t> indices = {3, 4, 5};
    // Different vertex configurations of a triangle whose parameter x is set to NaN during inactive_triangles tests
    const bool nanConfig[7][3] = {
        {true, true, true},  {true, false, false}, {false, true, false}, {false, false, true},
        {true, true, false}, {false, true, true},  {true, false, true},
    };
};

std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> SingleTriangleConfiguration::
    initBottomAccelerationStructures(Context &context, TestParams &testParams)
{
    DE_UNREF(context);

    // No other cases supported for the single triangle configuration.
    DE_ASSERT(testParams.instanceCustomIndexCase == InstanceCustomIndexCase::NONE);

    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> result;

    de::MovePtr<BottomLevelAccelerationStructure> bottomLevelAccelerationStructure =
        makeBottomLevelAccelerationStructure();

    unsigned int geometryCount = testParams.emptyASCase == EmptyAccelerationStructureCase::INACTIVE_TRIANGLES ? 4U : 1U;

    if (testParams.emptyASCase == EmptyAccelerationStructureCase::INACTIVE_TRIANGLES)
    {
        bottomLevelAccelerationStructure->setGeometryCount(geometryCount);

        de::SharedPtr<RaytracedGeometryBase> geometry;
        geometry = makeRaytracedGeometry(VK_GEOMETRY_TYPE_TRIANGLES_KHR, testParams.vertexFormat, testParams.indexType);

        for (unsigned int i = 0; i < geometryCount; i++)
        {
            auto customVertices(vertices);

            const auto nanValue = tcu::Float32::nan().asFloat();

            if (nanConfig[i][0])
                customVertices[3].x() = nanValue;
            if (nanConfig[i][1])
                customVertices[4].x() = nanValue;
            if (nanConfig[i][2])
                customVertices[5].x() = nanValue;

            for (auto it = begin(customVertices), eit = end(customVertices); it != eit; ++it)
                geometry->addVertex(*it);

            if (testParams.indexType != VK_INDEX_TYPE_NONE_KHR)
            {
                for (auto it = begin(indices), eit = end(indices); it != eit; ++it)
                    geometry->addIndex(*it);
            }
            bottomLevelAccelerationStructure->addGeometry(geometry);
        }
    }
    else
    {
        bottomLevelAccelerationStructure->setGeometryCount(geometryCount);

        uint32_t minAlign = 0;

        if (testParams.minAlign)
        {
            minAlign = getMisalignBytes(testParams.vertexFormat);
        }

        de::SharedPtr<RaytracedGeometryBase> geometry;
        geometry = makeRaytracedGeometry(VK_GEOMETRY_TYPE_TRIANGLES_KHR, testParams.vertexFormat, testParams.indexType,
                                         testParams.padVertices, minAlign);

        for (auto it = begin(vertices), eit = end(vertices); it != eit; ++it)
            geometry->addVertex(*it);

        if (testParams.indexType != VK_INDEX_TYPE_NONE_KHR)
        {
            for (auto it = begin(indices), eit = end(indices); it != eit; ++it)
                geometry->addIndex(*it);
        }
        bottomLevelAccelerationStructure->addGeometry(geometry);
    }

    result.push_back(de::SharedPtr<BottomLevelAccelerationStructure>(bottomLevelAccelerationStructure.release()));

    return result;
}

de::MovePtr<TopLevelAccelerationStructure> SingleTriangleConfiguration::initTopAccelerationStructure(
    Context &context, TestParams &testParams,
    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> &bottomLevelAccelerationStructures)
{
    DE_UNREF(context);
    DE_UNREF(testParams);

    // Unsupported in this configuration.
    DE_ASSERT(testParams.instanceCustomIndexCase == InstanceCustomIndexCase::NONE);

    de::MovePtr<TopLevelAccelerationStructure> result = makeTopLevelAccelerationStructure();
    result->setInstanceCount(1u);

    result->addInstance(bottomLevelAccelerationStructures[0]);

    return result;
}

void SingleTriangleConfiguration::initRayTracingShaders(de::MovePtr<RayTracingPipeline> &rayTracingPipeline,
                                                        Context &context, TestParams &testParams)
{
    DE_UNREF(testParams);
    const DeviceInterface &vkd = context.getDeviceInterface();
    const VkDevice device      = context.getDevice();

    rayTracingPipeline->addShader(VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                                  createShaderModule(vkd, device, context.getBinaryCollection().get("rgen_depth"), 0),
                                  0);
    rayTracingPipeline->addShader(VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
                                  createShaderModule(vkd, device, context.getBinaryCollection().get("chit_depth"), 0),
                                  1);
    rayTracingPipeline->addShader(VK_SHADER_STAGE_MISS_BIT_KHR,
                                  createShaderModule(vkd, device, context.getBinaryCollection().get("miss_depth"), 0),
                                  2);
}

void SingleTriangleConfiguration::initShaderBindingTables(de::MovePtr<RayTracingPipeline> &rayTracingPipeline,
                                                          Context &context, TestParams &testParams, VkPipeline pipeline,
                                                          uint32_t shaderGroupHandleSize,
                                                          uint32_t shaderGroupBaseAlignment,
                                                          de::MovePtr<BufferWithMemory> &raygenShaderBindingTable,
                                                          de::MovePtr<BufferWithMemory> &hitShaderBindingTable,
                                                          de::MovePtr<BufferWithMemory> &missShaderBindingTable)
{
    DE_UNREF(testParams);
    const DeviceInterface &vkd = context.getDeviceInterface();
    const VkDevice device      = context.getDevice();
    Allocator &allocator       = context.getDefaultAllocator();

    raygenShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
        vkd, device, pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 0, 1);
    hitShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
        vkd, device, pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 1, 1);
    missShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
        vkd, device, pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 2, 1);
}

bool pointInTriangle2D(const tcu::Vec3 &p, const tcu::Vec3 &p0, const tcu::Vec3 &p1, const tcu::Vec3 &p2)
{
    float s = p0.y() * p2.x() - p0.x() * p2.y() + (p2.y() - p0.y()) * p.x() + (p0.x() - p2.x()) * p.y();
    float t = p0.x() * p1.y() - p0.y() * p1.x() + (p0.y() - p1.y()) * p.x() + (p1.x() - p0.x()) * p.y();

    if ((s < 0) != (t < 0))
        return false;

    float a = -p1.y() * p2.x() + p0.y() * (p2.x() - p1.x()) + p0.x() * (p1.y() - p2.y()) + p1.x() * p2.y();

    return a < 0 ? (s <= 0 && s + t >= a) : (s >= 0 && s + t <= a);
}

bool SingleTriangleConfiguration::verifyImage(BufferWithMemory *resultBuffer, Context &context, TestParams &testParams)
{
    tcu::TextureFormat imageFormat  = vk::mapVkFormat(getResultImageFormat());
    tcu::TextureFormat vertexFormat = vk::mapVkFormat(testParams.vertexFormat);
    tcu::ConstPixelBufferAccess resultAccess(imageFormat, testParams.width, testParams.height, 1,
                                             resultBuffer->getAllocation().getHostPtr());

    std::vector<float> reference(testParams.width * testParams.height);
    tcu::PixelBufferAccess referenceAccess(imageFormat, testParams.width, testParams.height, 1, reference.data());

    // verify results
    tcu::Vec3 v0          = vertices[3];
    tcu::Vec3 v1          = vertices[4];
    tcu::Vec3 v2          = vertices[5];
    const int numChannels = tcu::getNumUsedChannels(vertexFormat.order);
    if (numChannels < 3)
    {
        v0.z() = 0.0f;
        v1.z() = 0.0f;
        v2.z() = 0.0f;
    }
    // XXX Hack
    if (testParams.vertexFormat == VK_FORMAT_A2B10G10R10_UNORM_PACK32)
    {
        v0.x() = std::max(v0.x(), 0.0f);
        v0.y() = std::max(v0.y(), 0.0f);
        v0.z() = std::max(v0.z(), 0.0f);
        v1.x() = std::max(v1.x(), 0.0f);
        v1.y() = std::max(v1.y(), 0.0f);
        v1.z() = std::max(v1.z(), 0.0f);
        v2.x() = std::max(v2.x(), 0.0f);
        v2.y() = std::max(v2.y(), 0.0f);
        v2.z() = std::max(v2.z(), 0.0f);
    }
    tcu::Vec3 abc = tcu::cross((v2 - v0), (v1 - v0));

    for (uint32_t j = 0; j < testParams.height; ++j)
    {
        float y = 0.1f + 0.2f * float(j) / float(testParams.height - 1);
        for (uint32_t i = 0; i < testParams.width; ++i)
        {
            float x         = 0.1f + 0.2f * float(i) / float(testParams.width - 1);
            float z         = (abc.x() * x + abc.y() * y) / abc.z();
            bool inTriangle = pointInTriangle2D(tcu::Vec3(x, y, z), v0, v1, v2);
            float refValue =
                ((inTriangle && testParams.emptyASCase == EmptyAccelerationStructureCase::NOT_EMPTY) ? 1.0f + z : 0.0f);
            referenceAccess.setPixel(tcu::Vec4(refValue, 0.0f, 0.0f, 1.0f), i, j);
        }
    }
    return tcu::floatThresholdCompare(context.getTestContext().getLog(), "Result comparison", "", referenceAccess,
                                      resultAccess, tcu::Vec4(0.01f), tcu::COMPARE_LOG_ON_ERROR);
}

VkFormat SingleTriangleConfiguration::getResultImageFormat()
{
    return VK_FORMAT_R32_SFLOAT;
}

size_t SingleTriangleConfiguration::getResultImageFormatSize()
{
    return sizeof(float);
}

VkClearValue SingleTriangleConfiguration::getClearValue()
{
    return makeClearValueColorF32(32.0f, 0.0f, 0.0f, 0.0f);
}

class UpdateableASConfiguration : public TestConfiguration
{
public:
    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> initBottomAccelerationStructures(
        Context &context, TestParams &testParams) override;
    de::MovePtr<TopLevelAccelerationStructure> initTopAccelerationStructure(
        Context &context, TestParams &testParams,
        std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> &bottomLevelAccelerationStructures) override;
    void initRayTracingShaders(de::MovePtr<RayTracingPipeline> &rayTracingPipeline, Context &context,
                               TestParams &testParams) override;
    void initShaderBindingTables(de::MovePtr<RayTracingPipeline> &rayTracingPipeline, Context &context,
                                 TestParams &testParams, VkPipeline pipeline, uint32_t shaderGroupHandleSize,
                                 uint32_t shaderGroupBaseAlignment,
                                 de::MovePtr<BufferWithMemory> &raygenShaderBindingTable,
                                 de::MovePtr<BufferWithMemory> &hitShaderBindingTable,
                                 de::MovePtr<BufferWithMemory> &missShaderBindingTable) override;
    bool verifyImage(BufferWithMemory *resultBuffer, Context &context, TestParams &testParams) override;
    VkFormat getResultImageFormat() override;
    size_t getResultImageFormatSize() override;
    VkClearValue getClearValue() override;

    const std::vector<tcu::Vec3> vertices = {
        tcu::Vec3(0.0f, 0.0f, 0.0f),    tcu::Vec3(0.5f, 0.0f, 0.0f),    tcu::Vec3(0.0f, 0.5f, 0.0f),
        tcu::Vec3(0.0f, 0.0f, -0.5f),   tcu::Vec3(0.5f, 0.0f, -0.5f),   tcu::Vec3(0.0f, 0.5f, -0.5f),
        tcu::Vec3(-0.9f, -0.9f, 0.0f),  tcu::Vec3(-0.4f, -0.9f, 0.0f),  tcu::Vec3(-0.9f, -0.4f, 0.0f),
        tcu::Vec3(-0.9f, -0.9f, -0.5f), tcu::Vec3(-0.4f, -0.9f, -0.5f), tcu::Vec3(-0.9f, -0.4f, -0.5f),
    };

    const std::vector<uint32_t> indices = {
        0, 1, 2, 6, 8, 7,
    };
};

std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> UpdateableASConfiguration::
    initBottomAccelerationStructures(Context &context, TestParams &testParams)
{
    DE_UNREF(context);

    // No other cases supported for the single triangle configuration.
    DE_ASSERT(testParams.instanceCustomIndexCase == InstanceCustomIndexCase::NONE);

    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> result;

    {
        de::MovePtr<BottomLevelAccelerationStructure> bottomLevelAccelerationStructure =
            makeBottomLevelAccelerationStructure();

        unsigned int geometryCount = 1U;

        bottomLevelAccelerationStructure->setGeometryCount(geometryCount);

        de::SharedPtr<RaytracedGeometryBase> geometry;
        geometry = makeRaytracedGeometry(VK_GEOMETRY_TYPE_TRIANGLES_KHR, testParams.vertexFormat, testParams.indexType);

        if (testParams.updateCase == UpdateCase::DEGENERATE)
        {
            // Make second triangle degenerate by collapsing vertices 3, 4, 5
            std::vector<tcu::Vec3> modifiedVertices = vertices;
            tcu::Vec3 centerPoint                   = (vertices[3] + vertices[4] + vertices[5]) / 3.0f;
            modifiedVertices[3]                     = centerPoint;
            modifiedVertices[4]                     = centerPoint;
            modifiedVertices[5]                     = centerPoint;

            for (auto it = begin(modifiedVertices), eit = end(modifiedVertices); it != eit; ++it)
                geometry->addVertex(*it);
        }
        else
        {
            for (auto it = begin(vertices), eit = end(vertices); it != eit; ++it)
                geometry->addVertex(*it);
        }

        if (testParams.indexType != VK_INDEX_TYPE_NONE_KHR)
        {
            for (auto it = begin(indices), eit = end(indices); it != eit; ++it)
                geometry->addIndex(*it);
        }

        bottomLevelAccelerationStructure->addGeometry(geometry);

        if (testParams.updateCase == UpdateCase::GEOMETRY_TRANSFORM)
            bottomLevelAccelerationStructure->setGeometryTransform(0u, identityMatrix3x4);

        result.push_back(de::SharedPtr<BottomLevelAccelerationStructure>(bottomLevelAccelerationStructure.release()));
    }
    return result;
}

de::MovePtr<TopLevelAccelerationStructure> UpdateableASConfiguration::initTopAccelerationStructure(
    Context &context, TestParams &testParams,
    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> &bottomLevelAccelerationStructures)
{
    DE_UNREF(context);
    DE_UNREF(testParams);

    // Unsupported in this configuration.
    DE_ASSERT(testParams.instanceCustomIndexCase == InstanceCustomIndexCase::NONE);

    de::MovePtr<TopLevelAccelerationStructure> result = makeTopLevelAccelerationStructure();
    result->setInstanceCount(1u);

    result->addInstance(bottomLevelAccelerationStructures[0]);

    return result;
}

void UpdateableASConfiguration::initRayTracingShaders(de::MovePtr<RayTracingPipeline> &rayTracingPipeline,
                                                      Context &context, TestParams &testParams)
{
    DE_UNREF(testParams);
    const DeviceInterface &vkd = context.getDeviceInterface();
    const VkDevice device      = context.getDevice();

    rayTracingPipeline->addShader(VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                                  createShaderModule(vkd, device, context.getBinaryCollection().get("rgen_depth"), 0),
                                  0);
    rayTracingPipeline->addShader(VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
                                  createShaderModule(vkd, device, context.getBinaryCollection().get("chit_depth"), 0),
                                  1);
    rayTracingPipeline->addShader(VK_SHADER_STAGE_MISS_BIT_KHR,
                                  createShaderModule(vkd, device, context.getBinaryCollection().get("miss_depth"), 0),
                                  2);
}

void UpdateableASConfiguration::initShaderBindingTables(de::MovePtr<RayTracingPipeline> &rayTracingPipeline,
                                                        Context &context, TestParams &testParams, VkPipeline pipeline,
                                                        uint32_t shaderGroupHandleSize,
                                                        uint32_t shaderGroupBaseAlignment,
                                                        de::MovePtr<BufferWithMemory> &raygenShaderBindingTable,
                                                        de::MovePtr<BufferWithMemory> &hitShaderBindingTable,
                                                        de::MovePtr<BufferWithMemory> &missShaderBindingTable)
{
    DE_UNREF(testParams);
    const DeviceInterface &vkd = context.getDeviceInterface();
    const VkDevice device      = context.getDevice();
    Allocator &allocator       = context.getDefaultAllocator();

    raygenShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
        vkd, device, pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 0, 1);
    hitShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
        vkd, device, pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 1, 1);
    missShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
        vkd, device, pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 2, 1);
}

bool UpdateableASConfiguration::verifyImage(BufferWithMemory *resultBuffer, Context &context, TestParams &testParams)
{
    tcu::TextureFormat imageFormat  = vk::mapVkFormat(getResultImageFormat());
    tcu::TextureFormat vertexFormat = vk::mapVkFormat(testParams.vertexFormat);
    tcu::ConstPixelBufferAccess resultAccess(imageFormat, testParams.width, testParams.height, 1,
                                             resultBuffer->getAllocation().getHostPtr());

    std::vector<float> reference(testParams.width * testParams.height);
    tcu::PixelBufferAccess referenceAccess(imageFormat, testParams.width, testParams.height, 1, reference.data());

    // verify results
    tcu::Vec3 v0          = vertices[3];
    tcu::Vec3 v1          = vertices[4];
    tcu::Vec3 v2          = vertices[5];
    const int numChannels = tcu::getNumUsedChannels(vertexFormat.order);
    if (numChannels < 3)
    {
        v0.z() = 0.0f;
        v1.z() = 0.0f;
        v2.z() = 0.0f;
    }

    for (uint32_t j = 0; j < testParams.height; ++j)
    {
        float y = 0.1f + 0.2f * float(j) / float(testParams.height - 1);
        for (uint32_t i = 0; i < testParams.width; ++i)
        {
            float x         = 0.1f + 0.2f * float(i) / float(testParams.width - 1);
            float z         = v0.z();
            bool inTriangle = pointInTriangle2D(tcu::Vec3(x, y, z), v0, v1, v2);
            float refValue =
                ((inTriangle && testParams.emptyASCase == EmptyAccelerationStructureCase::NOT_EMPTY) ? 1.0f - z : 0.0f);
            referenceAccess.setPixel(tcu::Vec4(refValue, 0.0f, 0.0f, 1.0f), i, j);
        }
    }
    return tcu::floatThresholdCompare(context.getTestContext().getLog(), "Result comparison", "", referenceAccess,
                                      resultAccess, tcu::Vec4(0.01f), tcu::COMPARE_LOG_ON_ERROR);
}

VkFormat UpdateableASConfiguration::getResultImageFormat()
{
    return VK_FORMAT_R32_SFLOAT;
}

size_t UpdateableASConfiguration::getResultImageFormatSize()
{
    return sizeof(float);
}

VkClearValue UpdateableASConfiguration::getClearValue()
{
    return makeClearValueColorF32(32.0f, 0.0f, 0.0f, 0.0f);
}

// Visualization helpers for complex geometry tests
namespace
{
// Convert complex geometry results to hit visualization surface (hit = white, miss = black)
void complexGeometryResultsToHitSurface(tcu::Surface &surface, const uint32_t *imageData, uint32_t width,
                                        uint32_t height)
{
    DE_ASSERT(surface.getWidth() == static_cast<int>(width));
    DE_ASSERT(surface.getHeight() == static_cast<int>(height));

    for (uint32_t y = 0; y < height; ++y)
    {
        for (uint32_t x = 0; x < width; ++x)
        {
            const uint32_t pixelIndex = y * width + x;
            const uint32_t baseOffset = pixelIndex * 4u;
            const uint32_t hit        = imageData[baseOffset + 0];
            const tcu::RGBA color     = (hit != 0u) ? tcu::RGBA::white() : tcu::RGBA::black();
            surface.setPixel(static_cast<int>(x), static_cast<int>(y), color);
        }
    }
}

// Convert complex geometry results to depth visualization (closer = brighter)
void complexGeometryResultsToDepthSurface(tcu::Surface &surface, const uint32_t *imageData, uint32_t width,
                                          uint32_t height)
{
    DE_ASSERT(surface.getWidth() == static_cast<int>(width));
    DE_ASSERT(surface.getHeight() == static_cast<int>(height));

    // First pass: find min/max t values for normalization
    float tMin = FLT_MAX;
    float tMax = 0.0f;
    for (uint32_t y = 0; y < height; ++y)
    {
        for (uint32_t x = 0; x < width; ++x)
        {
            const uint32_t pixelIndex = y * width + x;
            const uint32_t baseOffset = pixelIndex * 4u;
            const uint32_t hit        = imageData[baseOffset + 0];
            if (hit != 0u)
            {
                const float tValue = deUint32BitsToFloat(imageData[baseOffset + 1]);
                tMin               = de::min(tMin, tValue);
                tMax               = de::max(tMax, tValue);
            }
        }
    }

    // Second pass: generate grayscale visualization
    const float tRange = tMax - tMin;
    for (uint32_t y = 0; y < height; ++y)
    {
        for (uint32_t x = 0; x < width; ++x)
        {
            const uint32_t pixelIndex = y * width + x;
            const uint32_t baseOffset = pixelIndex * 4u;
            const uint32_t hit        = imageData[baseOffset + 0];

            tcu::RGBA color;
            if (hit != 0u)
            {
                const float tValue = deUint32BitsToFloat(imageData[baseOffset + 1]);
                // Normalize to [0, 1] - closer hits are brighter
                const float normalized  = (tRange > 0.0f) ? (1.0f - (tValue - tMin) / tRange) : 1.0f;
                const uint8_t intensity = static_cast<uint8_t>(de::clamp(normalized * 255.0f, 0.0f, 255.0f));
                color                   = tcu::RGBA(intensity, intensity, intensity, 255);
            }
            else
            {
                color = tcu::RGBA::black();
            }
            surface.setPixel(static_cast<int>(x), static_cast<int>(y), color);
        }
    }
}

// Convert complex geometry results to primitive ID visualization (different colors for different primitives)
void complexGeometryResultsToPrimitiveIdSurface(tcu::Surface &surface, const uint32_t *imageData, uint32_t width,
                                                uint32_t height)
{
    DE_ASSERT(surface.getWidth() == static_cast<int>(width));
    DE_ASSERT(surface.getHeight() == static_cast<int>(height));

    static const uint32_t knuthPrime = 2654435761u;

    for (uint32_t y = 0; y < height; ++y)
    {
        for (uint32_t x = 0; x < width; ++x)
        {
            const uint32_t pixelIndex = y * width + x;
            const uint32_t baseOffset = pixelIndex * 4u;
            const uint32_t hit        = imageData[baseOffset + 0];

            tcu::RGBA color;
            if (hit != 0u)
            {
                const uint32_t primIndex = imageData[baseOffset + 2];
                // Generate pseudo-random color from primitive index
                const uint32_t hash = primIndex * knuthPrime;
                const uint8_t r     = static_cast<uint8_t>((hash >> 16) & 0xFFu);
                const uint8_t g     = static_cast<uint8_t>((hash >> 8) & 0xFFu);
                const uint8_t b     = static_cast<uint8_t>(hash & 0xFFu);
                color               = tcu::RGBA(r, g, b, 255);
            }
            else
            {
                color = tcu::RGBA::black();
            }
            surface.setPixel(static_cast<int>(x), static_cast<int>(y), color);
        }
    }
}
} // anonymous namespace

class ComplexGeometryConfiguration : public TestConfiguration
{
public:
    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> initBottomAccelerationStructures(
        Context &context, TestParams &testParams) override;
    de::MovePtr<TopLevelAccelerationStructure> initTopAccelerationStructure(
        Context &context, TestParams &testParams,
        std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> &bottomLevelAccelerationStructures) override;
    void initRayTracingShaders(de::MovePtr<RayTracingPipeline> &rayTracingPipeline, Context &context,
                               TestParams &testParams) override;
    void initShaderBindingTables(de::MovePtr<RayTracingPipeline> &rayTracingPipeline, Context &context,
                                 TestParams &testParams, VkPipeline pipeline, uint32_t shaderGroupHandleSize,
                                 uint32_t shaderGroupBaseAlignment,
                                 de::MovePtr<BufferWithMemory> &raygenShaderBindingTable,
                                 de::MovePtr<BufferWithMemory> &hitShaderBindingTable,
                                 de::MovePtr<BufferWithMemory> &missShaderBindingTable) override;
    bool verifyImage(BufferWithMemory *resultBuffer, Context &context, TestParams &testParams) override;
    VkFormat getResultImageFormat() override;
    size_t getResultImageFormatSize() override;
    VkClearValue getClearValue() override;
};

std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> ComplexGeometryConfiguration::
    initBottomAccelerationStructures(Context &context, TestParams &testParams)
{
    DE_UNREF(context);
    DE_ASSERT(testParams.complexGeometryModel != ComplexGeometryModel::NONE);
    DE_ASSERT(testParams.instanceCustomIndexCase == InstanceCustomIndexCase::NONE);

    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> result;

    ComplexModelData modelData = getComplexModelData(testParams.complexGeometryModel);

    de::MovePtr<BottomLevelAccelerationStructure> bottomLevelAccelerationStructure =
        makeBottomLevelAccelerationStructure();
    bottomLevelAccelerationStructure->setGeometryCount(1);

    de::SharedPtr<RaytracedGeometryBase> geometry;
    geometry = makeRaytracedGeometry(VK_GEOMETRY_TYPE_TRIANGLES_KHR, testParams.vertexFormat, testParams.indexType);

    // Load vertices from the complex model
    for (uint32_t i = 0; i < modelData.numVertices; ++i)
    {
        const float *v = &modelData.vertices[i * 3];
        geometry->addVertex(tcu::Vec3(v[0], v[1], v[2]));
    }

    // Add indices if needed (models are already triangulated)
    if (testParams.indexType != VK_INDEX_TYPE_NONE_KHR)
    {
        for (uint32_t i = 0; i < modelData.numTriangles * 3; ++i)
        {
            geometry->addIndex(i);
        }
    }

    bottomLevelAccelerationStructure->addGeometry(geometry);
    result.push_back(de::SharedPtr<BottomLevelAccelerationStructure>(bottomLevelAccelerationStructure.release()));

    return result;
}

de::MovePtr<TopLevelAccelerationStructure> ComplexGeometryConfiguration::initTopAccelerationStructure(
    Context &context, TestParams &testParams,
    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> &bottomLevelAccelerationStructures)
{
    DE_UNREF(context);
    DE_ASSERT(testParams.instanceCustomIndexCase == InstanceCustomIndexCase::NONE);

    de::MovePtr<TopLevelAccelerationStructure> result = makeTopLevelAccelerationStructure();

    if (testParams.topTestType == TopTestType::DIFFERENT_INSTANCES)
    {
        const uint32_t instanceCount = 4u;
        result->setInstanceCount(instanceCount);

        const auto instanceFlags = getCullFlags(testParams.cullFlags);

        for (uint32_t i = 0; i < instanceCount; ++i)
        {
            const float quadrantSize = 1.5f;
            const float offsetX      = (static_cast<float>(i % 2u)) * quadrantSize - quadrantSize / 2.0f;
            const float offsetY      = (static_cast<float>(i / 2u)) * quadrantSize - quadrantSize / 2.0f;
            const float scale        = 0.75f;

            const VkTransformMatrixKHR transform = {
                {{scale, 0.0f, 0.0f, offsetX}, {0.0f, scale, 0.0f, offsetY}, {0.0f, 0.0f, scale, 0.0f}}};

            result->addInstance(bottomLevelAccelerationStructures[0], transform, i, 0xFFu, 0u, instanceFlags);
        }
    }
    else
    {
        result->setInstanceCount(1);

        const float scale                    = 1.5f;
        const VkTransformMatrixKHR transform = {
            {{scale, 0.0f, 0.0f, 0.0f}, {0.0f, scale, 0.0f, 0.0f}, {0.0f, 0.0f, scale, 0.0f}}};

        result->addInstance(bottomLevelAccelerationStructures[0], transform);
    }

    return result;
}

void ComplexGeometryConfiguration::initRayTracingShaders(de::MovePtr<RayTracingPipeline> &rayTracingPipeline,
                                                         Context &context, TestParams &testParams)
{
    DE_UNREF(testParams);
    const DeviceInterface &vkd = context.getDeviceInterface();
    const VkDevice device      = context.getDevice();

    rayTracingPipeline->addShader(VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                                  createShaderModule(vkd, device, context.getBinaryCollection().get("rgen_complex"), 0),
                                  0);
    rayTracingPipeline->addShader(VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
                                  createShaderModule(vkd, device, context.getBinaryCollection().get("chit_complex"), 0),
                                  1);
    rayTracingPipeline->addShader(VK_SHADER_STAGE_MISS_BIT_KHR,
                                  createShaderModule(vkd, device, context.getBinaryCollection().get("miss_complex"), 0),
                                  2);
}

void ComplexGeometryConfiguration::initShaderBindingTables(de::MovePtr<RayTracingPipeline> &rayTracingPipeline,
                                                           Context &context, TestParams &testParams,
                                                           VkPipeline pipeline, uint32_t shaderGroupHandleSize,
                                                           uint32_t shaderGroupBaseAlignment,
                                                           de::MovePtr<BufferWithMemory> &raygenShaderBindingTable,
                                                           de::MovePtr<BufferWithMemory> &hitShaderBindingTable,
                                                           de::MovePtr<BufferWithMemory> &missShaderBindingTable)
{
    DE_UNREF(testParams);
    const DeviceInterface &vkd = context.getDeviceInterface();
    const VkDevice device      = context.getDevice();
    Allocator &allocator       = context.getDefaultAllocator();

    raygenShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
        vkd, device, pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 0, 1);
    hitShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
        vkd, device, pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 1, 1);
    missShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
        vkd, device, pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 2, 1);
}

VkFormat ComplexGeometryConfiguration::getResultImageFormat()
{
    return VK_FORMAT_R32G32B32A32_UINT;
}

size_t ComplexGeometryConfiguration::getResultImageFormatSize()
{
    return sizeof(uint32_t) * 4;
}

VkClearValue ComplexGeometryConfiguration::getClearValue()
{
    return makeClearValueColorU32(0u, 0u, 0u, 0u);
}

bool ComplexGeometryConfiguration::verifyImage(BufferWithMemory *resultBuffer, Context &context, TestParams &testParams)
{
    DE_UNREF(context);

    // Read results from storage image (R32G32B32A32_UINT format)
    // Each ray maps to one pixel at (x, y) = (gl_LaunchIDEXT.x, gl_LaunchIDEXT.y)
    // Each pixel contains uvec4(hit, tValue_bits, primitiveIndex, geometryIndex)
    const uint32_t width      = testParams.width;
    const uint32_t height     = testParams.height;
    const uint32_t totalRays  = width * height;
    const uint32_t *imageData = reinterpret_cast<const uint32_t *>(resultBuffer->getAllocation().getHostPtr());

    uint32_t hitCount          = 0u;
    uint32_t maxPrimitiveIndex = 0u;
    float minTValue            = FLT_MAX;
    float maxTValue            = 0.0f;

    for (uint32_t y = 0; y < height; ++y)
    {
        for (uint32_t x = 0; x < width; ++x)
        {
            const uint32_t pixelIndex = y * width + x;
            const uint32_t baseOffset = pixelIndex * 4u;           // 4 components per pixel (rgba32ui)
            const uint32_t hit        = imageData[baseOffset + 0]; // First component is hit flag
            if (hit != 0)
            {
                ++hitCount;
                const float tValue       = *reinterpret_cast<const float *>(&imageData[baseOffset + 1]);
                const uint32_t primIndex = imageData[baseOffset + 2];

                maxPrimitiveIndex = de::max(maxPrimitiveIndex, primIndex);
                minTValue         = de::min(minTValue, tValue);
                maxTValue         = de::max(maxTValue, tValue);
            }
        }
    }

    tcu::TestLog &log         = context.getTestContext().getLog();
    const float hitPercentage = (100.0f * static_cast<float>(hitCount)) / static_cast<float>(totalRays);

    // Expected hit rates based on deterministic geometry testing
    const std::map<ComplexGeometryModel, float> expectedHitRates = {
        {ComplexGeometryModel::ICOSPHERE, 63.0},
        {ComplexGeometryModel::TERRAIN, 36.0},
        {ComplexGeometryModel::TORUSKNOT, 45.0},
        {ComplexGeometryModel::TRIANGLESOUP, 31.0},
    };

    auto it = expectedHitRates.find(testParams.complexGeometryModel);
    if (it == expectedHitRates.end())
    {
        log << tcu::TestLog::Message << "ERROR: Unknown complex geometry model" << tcu::TestLog::EndMessage;
        return false;
    }

    const float expectedHitRate = it->second;
    const float tolerance       = 0.5f;
    ComplexModelData modelData  = getComplexModelData(testParams.complexGeometryModel);

    log << tcu::TestLog::Message << "Complex geometry test results:" << tcu::TestLog::EndMessage;
    log << tcu::TestLog::Message << "Total rays: " << totalRays << tcu::TestLog::EndMessage;
    log << tcu::TestLog::Message << "Hits: " << hitCount << " (" << hitPercentage << "%)" << tcu::TestLog::EndMessage;

    if (hitCount > 0)
    {
        log << tcu::TestLog::Message << "Max primitive index: " << maxPrimitiveIndex << " (of "
            << (modelData.numTriangles - 1) << " max)" << tcu::TestLog::EndMessage;
        log << tcu::TestLog::Message << "T-value range: [" << minTValue << ", " << maxTValue << "]"
            << tcu::TestLog::EndMessage;
    }

    log << tcu::TestLog::Message << "  Expected hit rate: " << expectedHitRate << "% (+/-" << tolerance << "%)"
        << tcu::TestLog::EndMessage;

    bool testPassed         = true;
    std::string errorReason = "";

    // Verify hit rate is within acceptable range
    if (de::abs(hitPercentage - expectedHitRate) > tolerance)
    {
        testPassed  = false;
        errorReason = "Hit rate " + de::toString(hitPercentage) + "% differs from expected " +
                      de::toString(expectedHitRate) + "% by more than " + de::toString(tolerance) + "%";
    }
    // Verify that primitive indices are within valid range
    else if (maxPrimitiveIndex >= modelData.numTriangles)
    {
        testPassed  = false;
        errorReason = "Invalid primitive index " + de::toString(maxPrimitiveIndex) + " (model has " +
                      de::toString(modelData.numTriangles) + " triangles)";
    }
    // Verify t-values are reasonable based on scene geometry
    else if (minTValue < 1.0f || maxTValue > 5.0f)
    {
        testPassed  = false;
        errorReason = "T-value out of expected range [1.0, 5.0]: [" + de::toString(minTValue) + ", " +
                      de::toString(maxTValue) + "]";
    }

    if (!testPassed)
    {
        log << tcu::TestLog::Message << "ERROR: " << errorReason << tcu::TestLog::EndMessage;
        log << tcu::TestLog::Message << "This indicates an issue with acceleration structure construction or traversal"
            << tcu::TestLog::EndMessage;

        uint32_t samplesLogged = 0;
        log << tcu::TestLog::Message << "Sample hits:" << tcu::TestLog::EndMessage;
        for (uint32_t y = 0; y < height && samplesLogged < 5; ++y)
        {
            for (uint32_t x = 0; x < width && samplesLogged < 5; ++x)
            {
                const uint32_t pixelIndex = y * width + x;
                const uint32_t baseOffset = pixelIndex * 4u;
                const uint32_t hit        = imageData[baseOffset + 0];
                if (hit != 0)
                {
                    const float tValue       = *reinterpret_cast<const float *>(&imageData[baseOffset + 1]);
                    const uint32_t primIndex = imageData[baseOffset + 2];
                    const uint32_t geomIndex = imageData[baseOffset + 3];
                    log << tcu::TestLog::Message << "Ray (" << x << "," << y << "): t=" << tValue
                        << ", prim=" << primIndex << ", geom=" << geomIndex << tcu::TestLog::EndMessage;
                    ++samplesLogged;
                }
            }
        }

        tcu::Surface hitSurface(static_cast<int>(width), static_cast<int>(height));
        tcu::Surface depthSurface(static_cast<int>(width), static_cast<int>(height));
        tcu::Surface primIdSurface(static_cast<int>(width), static_cast<int>(height));

        complexGeometryResultsToHitSurface(hitSurface, imageData, width, height);
        complexGeometryResultsToDepthSurface(depthSurface, imageData, width, height);
        complexGeometryResultsToPrimitiveIdSurface(primIdSurface, imageData, width, height);

        log << tcu::TestLog::ImageSet("ComplexGeometryVisualization", "Results visualization")
            << tcu::TestLog::Image("HitMask", "Ray hit mask", hitSurface)
            << tcu::TestLog::Image("Depth", "Ray hit depth", depthSurface)
            << tcu::TestLog::Image("PrimitiveID", "Primitive ID visualization", primIdSurface)
            << tcu::TestLog::EndImageSet;

        return false;
    }

    return true;
}

void commonASTestsCheckSupport(Context &context)
{
    context.requireInstanceFunctionality("VK_KHR_get_physical_device_properties2");
    context.requireDeviceFunctionality("VK_KHR_acceleration_structure");
    context.requireDeviceFunctionality("VK_KHR_ray_tracing_pipeline");

    const VkPhysicalDeviceRayTracingPipelineFeaturesKHR &rayTracingPipelineFeaturesKHR =
        context.getRayTracingPipelineFeatures();
    if (rayTracingPipelineFeaturesKHR.rayTracingPipeline == false)
        TCU_THROW(NotSupportedError, "Requires VkPhysicalDeviceRayTracingPipelineFeaturesKHR.rayTracingPipeline");

    const VkPhysicalDeviceAccelerationStructureFeaturesKHR &accelerationStructureFeaturesKHR =
        context.getAccelerationStructureFeatures();
    if (accelerationStructureFeaturesKHR.accelerationStructure == false)
        TCU_THROW(TestError, "VK_KHR_ray_tracing_pipeline requires "
                             "VkPhysicalDeviceAccelerationStructureFeaturesKHR.accelerationStructure");
}

class RayTracingASBasicTestCase : public TestCase
{
public:
    RayTracingASBasicTestCase(tcu::TestContext &context, const char *name, const TestParams &data);
    ~RayTracingASBasicTestCase(void) = default;

    void checkSupport(Context &context) const override;
    void initPrograms(SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override;

protected:
    TestParams m_data;
};

// Same as RayTracingASBasicTestCase but it will only initialize programs for SingleTriangleConfiguration and use hand-tuned SPIR-V
// assembly.
class RayTracingASFuncArgTestCase : public RayTracingASBasicTestCase
{
public:
    RayTracingASFuncArgTestCase(tcu::TestContext &context, const char *name, const TestParams &data);
    ~RayTracingASFuncArgTestCase(void) = default;

    void initPrograms(SourceCollections &programCollection) const override;
};

class RayTracingASBasicTestInstance;

class RayTracingASComplexGeometryTestCase : public TestCase
{
public:
    RayTracingASComplexGeometryTestCase(tcu::TestContext &context, const char *name, const TestParams &data);
    ~RayTracingASComplexGeometryTestCase(void);

    void checkSupport(Context &context) const override;
    void initPrograms(SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override;

protected:
    TestParams m_data;
};

RayTracingASComplexGeometryTestCase::RayTracingASComplexGeometryTestCase(tcu::TestContext &context, const char *name,
                                                                         const TestParams &data)
    : vkt::TestCase(context, name)
    , m_data(data)
{
}

RayTracingASComplexGeometryTestCase::~RayTracingASComplexGeometryTestCase(void)
{
}

void RayTracingASComplexGeometryTestCase::checkSupport(Context &context) const
{
    context.requireInstanceFunctionality("VK_KHR_get_physical_device_properties2");
    context.requireDeviceFunctionality("VK_KHR_acceleration_structure");
    context.requireDeviceFunctionality("VK_KHR_ray_tracing_pipeline");

    const VkPhysicalDeviceAccelerationStructureFeaturesKHR &accelerationStructureFeaturesKHR =
        context.getAccelerationStructureFeatures();
    if (m_data.buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR &&
        accelerationStructureFeaturesKHR.accelerationStructureHostCommands == false)
        TCU_THROW(NotSupportedError,
                  "Requires VkPhysicalDeviceAccelerationStructureFeaturesKHR.accelerationStructureHostCommands");

    checkAccelerationStructureVertexBufferFormat(context.getInstanceInterface(), context.getPhysicalDevice(),
                                                 m_data.vertexFormat);
}

void RayTracingASComplexGeometryTestCase::initPrograms(SourceCollections &programCollection) const
{
    const vk::ShaderBuildOptions buildOptions(programCollection.usedVulkanVersion, vk::SPIRV_VERSION_1_4, 0u, true);

    {
        std::stringstream css;
        css << "#version 460 core\n"
            << "#extension GL_EXT_ray_tracing : require\n"
            << "layout(rgba32ui, set = 0, binding = 0) uniform uimage2D result;\n"
            << "layout(set = 0, binding = 1) uniform accelerationStructureEXT topLevelAS;\n"
            << "layout(location = 0) rayPayloadEXT vec4 hitValue;\n"
            << "\n"
            << "void main()\n"
            << "{\n"
            << "  float tmin = 0.0;\n"
            << "  float tmax = 10.0;\n"
            << "  float u = (float(gl_LaunchIDEXT.x) / float(gl_LaunchSizeEXT.x - 1u)) * 3.0 - 1.5;\n"
            << "  float v = (float(gl_LaunchIDEXT.y) / float(gl_LaunchSizeEXT.y - 1u)) * 3.0 - 1.5;\n"
            << "  vec3 origin = vec3(u, v, 3.0);\n"
            << "  vec3 direction = vec3(0.0, 0.0, -1.0);\n"
            << "  hitValue = vec4(0.0);\n"
            << "  traceRayEXT(topLevelAS, 0, 0xFF, 0, 0, 0, origin, tmin, direction, tmax, 0);\n"
            << "}\n";
        programCollection.glslSources.add("rgen_complex")
            << glu::RaygenSource(updateRayTracingGLSL(css.str())) << buildOptions;
    }

    {
        std::stringstream css;
        css << "#version 460 core\n"
            << "#extension GL_EXT_ray_tracing : require\n"
            << "layout(rgba32ui, set = 0, binding = 0) uniform uimage2D result;\n"
            << "layout(location = 0) rayPayloadInEXT vec4 hitValue;\n"
            << "\n"
            << "void main()\n"
            << "{\n"
            << "  ivec2 rayPos = ivec2(gl_LaunchIDEXT.xy);\n"
            << "  \n"
            << "  uvec4 data = uvec4(\n"
            << "    1u,                              // hit flag\n"
            << "    floatBitsToUint(gl_HitTEXT),     // tValue\n"
            << "    gl_PrimitiveID,                  // primitiveIndex\n"
            << "    gl_GeometryIndexEXT              // geometryIndex\n"
            << "  );\n"
            << "  \n"
            << "  imageStore(result, rayPos, data);\n"
            << "  \n"
            << "  hitValue = vec4(1.0);\n"
            << "}\n";
        programCollection.glslSources.add("chit_complex")
            << glu::ClosestHitSource(updateRayTracingGLSL(css.str())) << buildOptions;
    }

    {
        std::stringstream css;
        css << "#version 460 core\n"
            << "#extension GL_EXT_ray_tracing : require\n"
            << "layout(rgba32ui, set = 0, binding = 0) uniform uimage2D result;\n"
            << "layout(location = 0) rayPayloadInEXT vec4 hitValue;\n"
            << "\n"
            << "void main()\n"
            << "{\n"
            << "  ivec2 rayPos = ivec2(gl_LaunchIDEXT.xy);\n"
            << "  imageStore(result, rayPos, uvec4(0u, 0, 0, 0));\n"
            << "}\n";
        programCollection.glslSources.add("miss_complex")
            << glu::MissSource(updateRayTracingGLSL(css.str())) << buildOptions;
    }
}

class RayTracingASBasicTestInstance : public TestInstance
{
public:
    RayTracingASBasicTestInstance(Context &context, const TestParams &data);
    ~RayTracingASBasicTestInstance(void) = default;
    tcu::TestStatus iterate(void) override;

protected:
    bool iterateNoWorkers(void);
    bool iterateWithWorkers(void);
    de::MovePtr<BufferWithMemory> runTest(const uint32_t workerThreadsCount);

private:
    TestParams m_data;
};

RayTracingASBasicTestCase::RayTracingASBasicTestCase(tcu::TestContext &context, const char *name,
                                                     const TestParams &data)
    : vkt::TestCase(context, name)
    , m_data(data)
{
}

void RayTracingASBasicTestCase::checkSupport(Context &context) const
{
    commonASTestsCheckSupport(context);

    const VkPhysicalDeviceAccelerationStructureFeaturesKHR &accelerationStructureFeaturesKHR =
        context.getAccelerationStructureFeatures();
    if (m_data.buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR &&
        accelerationStructureFeaturesKHR.accelerationStructureHostCommands == false)
        TCU_THROW(NotSupportedError,
                  "Requires VkPhysicalDeviceAccelerationStructureFeaturesKHR.accelerationStructureHostCommands");

    if (m_data.useDeviceAddressCommands)
        context.requireDeviceFunctionality("VK_KHR_device_address_commands");

    if (m_data.useCullMask)
        context.requireDeviceFunctionality("VK_KHR_ray_tracing_maintenance1");

    // Check supported vertex format.
    checkAccelerationStructureVertexBufferFormat(context.getInstanceInterface(), context.getPhysicalDevice(),
                                                 m_data.vertexFormat);

    // Check support for sparse binding resources
    if ((m_data.resResidency == ResourceResidency::SPARSE_BINDING) &&
        (context.getDeviceFeatures().sparseBinding == VK_FALSE))
    {
        TCU_THROW(NotSupportedError, "sparseBinding feature is not supported");
    }
}

void RayTracingASBasicTestCase::initPrograms(SourceCollections &programCollection) const
{
    bool storeInRGen = false;
    bool storeInAHit = false;
    bool storeInCHit = false;
    bool storeInISec = false;

    switch (m_data.instanceCustomIndexCase)
    {
    case InstanceCustomIndexCase::NONE:
        storeInRGen = true;
        break;
    case InstanceCustomIndexCase::CLOSEST_HIT:
        storeInCHit = true;
        break;
    case InstanceCustomIndexCase::ANY_HIT:
        storeInAHit = true;
        break;
    case InstanceCustomIndexCase::INTERSECTION:
        storeInISec = true;
        break;
    default:
        DE_ASSERT(false);
        break;
    }

    const std::string imageDeclaration = "layout(r32i, set = 0, binding = 0) uniform iimage2D result;\n";
    const std::string storeCustomIndex =
        "  imageStore(result, ivec2(gl_LaunchIDEXT.xy), ivec4(gl_InstanceCustomIndexEXT, 0, 0, 1));\n";
    const std::string storeCullMask =
        "  imageStore(result, ivec2(gl_LaunchIDEXT.xy), ivec4(gl_CullMaskEXT, 0, 0, 1));\n";
    const vk::ShaderBuildOptions buildOptions(programCollection.usedVulkanVersion, vk::SPIRV_VERSION_1_4, 0u, true);

    {
        std::stringstream css;
        css << "#version 460 core\n"
            << "#extension GL_EXT_ray_tracing : require\n"
            << "layout(location = 0) rayPayloadEXT ivec4 hitValue;\n";

        if (storeInRGen)
            css << imageDeclaration;

        css << "layout(set = 0, binding = 1) uniform accelerationStructureEXT topLevelAS;\n"
            << "\n"
            << "void main()\n"
            << "{\n"
            << "  float tmin      = 0.0;\n"
            << "  float tmax      = 1.0;\n"
            << "  vec3  origin    = vec3(float(gl_LaunchIDEXT.x) + 0.5f, float(gl_LaunchIDEXT.y) + 0.5f, 0.5);\n"
            << "  vec3  direction = vec3(0.0,0.0,-1.0);\n"
            << "  hitValue        = ivec4(0,0,0,0);\n"
            << "  traceRayEXT(topLevelAS, "
            << ((m_data.cullFlags == InstanceCullFlags::NONE) ? "0, " : "gl_RayFlagsCullBackFacingTrianglesEXT, ")
            << m_data.cullMask << ", 0, 0, 0, origin, tmin, direction, tmax, 0);\n";

        if (storeInRGen)
            css << "  imageStore(result, ivec2(gl_LaunchIDEXT.xy), hitValue);\n";

        css << "}\n";

        programCollection.glslSources.add("rgen") << glu::RaygenSource(updateRayTracingGLSL(css.str())) << buildOptions;
    }

    {
        std::stringstream css;
        css << "#version 460 core\n"
            << "#extension GL_EXT_ray_tracing : require\n"
            << ((m_data.useCullMask) ? "#extension GL_EXT_ray_cull_mask : require\n" : "\n")
            << "layout(location = 0) rayPayloadInEXT ivec4 hitValue;\n";

        if (storeInCHit)
            css << imageDeclaration;

        css << "void main()\n"
            << "{\n"
            << "  hitValue = ivec4(2,0,0,1);\n";

        if (storeInCHit)
        {
            if (m_data.useCullMask)
            {
                css << storeCullMask;
            }
            else
            {
                css << storeCustomIndex;
            }
        }

        css << "}\n";

        programCollection.glslSources.add("chit")
            << glu::ClosestHitSource(updateRayTracingGLSL(css.str())) << buildOptions;
    }

    if (storeInAHit)
    {
        std::stringstream css;
        css << "#version 460 core\n"
            << "#extension GL_EXT_ray_tracing : require\n"
            << ((m_data.useCullMask) ? "#extension GL_EXT_ray_cull_mask : require\n" : "\n") << imageDeclaration
            << "void main()\n"
            << "{\n"
            << ((m_data.useCullMask) ? storeCullMask : storeCustomIndex) << "}\n";

        programCollection.glslSources.add("ahit") << glu::AnyHitSource(updateRayTracingGLSL(css.str())) << buildOptions;
    }

    {
        std::stringstream css;
        css << "#version 460 core\n"
            << "#extension GL_EXT_ray_tracing : require\n"
            << ((m_data.useCullMask) ? "#extension GL_EXT_ray_cull_mask : require\n" : "\n")
            << "hitAttributeEXT ivec4 hitAttribute;\n";

        if (storeInISec)
            css << imageDeclaration;

        css << "void main()\n"
            << "{\n"
            << "  hitAttribute = ivec4(0,0,0,0);\n"
            << "  reportIntersectionEXT(0.5f, 0);\n";
        if (storeInISec)
        {
            if (m_data.useCullMask)
            {
                css << storeCullMask;
            }
            else
            {
                css << storeCustomIndex;
            }
        }

        css << "}\n";

        programCollection.glslSources.add("isect")
            << glu::IntersectionSource(updateRayTracingGLSL(css.str())) << buildOptions;
    }

    {
        std::stringstream css;
        css << "#version 460 core\n"
            << "#extension GL_EXT_ray_tracing : require\n"
            << ((m_data.useCullMask) ? "#extension GL_EXT_ray_cull_mask : require\n" : "\n")
            << "layout(location = 0) rayPayloadInEXT ivec4 hitValue;\n";

        if (!storeInRGen)
            css << imageDeclaration;

        css << "void main()\n"
            << "{\n"
            << "  hitValue = ivec4(1,0,0,1);\n";
        if (!storeInRGen)
        {
            if (m_data.useCullMask)
            {
                css << "  imageStore(result, ivec2(gl_LaunchIDEXT.xy), ivec4(bitfieldReverse(uint(gl_CullMaskEXT)), 0, "
                       "0, 1)); \n";
            }
            else
            {
                css << "  imageStore(result, ivec2(gl_LaunchIDEXT.xy), hitValue);\n";
            }
        }

        css << "}\n";

        programCollection.glslSources.add("miss") << glu::MissSource(updateRayTracingGLSL(css.str())) << buildOptions;
    }

    {
        std::stringstream css;
        css << "#version 460 core\n"
               "#extension GL_EXT_ray_tracing : require\n"
               "layout(location = 0) rayPayloadEXT vec4 hitValue;\n"
               "layout(r32f, set = 0, binding = 0) uniform image2D result;\n"
               "layout(set = 0, binding = 1) uniform accelerationStructureEXT topLevelAS;\n"
               "\n"
               "vec3 calculateOrigin(vec3 zeroOrigin, vec3 xAxis, vec3 yAxis)\n"
               "{\n"
               "  return zeroOrigin + (float(gl_LaunchIDEXT.x)/float(gl_LaunchSizeEXT.x-1)) * xAxis + "
               "(float(gl_LaunchIDEXT.y)/float(gl_LaunchSizeEXT.y-1)) * yAxis;\n"
               "}\n"
               "\n"
               "void main()\n"
               "{\n"
               "  float tmin      = 0.0;\n"
               "  float tmax      = 2.0;\n"
               "  vec3  origin    = calculateOrigin( vec3(0.1,0.1,1.0), vec3(0.2,0.0,0.0), vec3(0.0,0.2,0.0) );\n"
               "  vec3  direction = vec3(0.0,0.0,-1.0);\n"
               "  hitValue        = vec4(0.0,0.0,0.0,0.0);\n"
               "  traceRayEXT(topLevelAS, 0, 0xFF, 0, 0, 0, origin, tmin, direction, tmax, 0);\n"
               "  imageStore(result, ivec2(gl_LaunchIDEXT.xy), hitValue);\n"
               "}\n";
        programCollection.glslSources.add("rgen_depth")
            << glu::RaygenSource(updateRayTracingGLSL(css.str())) << buildOptions;
    }

    {
        std::stringstream css;
        css << "#version 460 core\n"
               "#extension GL_EXT_ray_tracing : require\n"
               "layout(location = 0) rayPayloadInEXT vec4 hitValue;\n"
               "void main()\n"
               "{\n"
               "  hitValue = vec4(gl_RayTmaxEXT,0.0,0.0,1.0);\n"
               "}\n";

        programCollection.glslSources.add("chit_depth")
            << glu::ClosestHitSource(updateRayTracingGLSL(css.str())) << buildOptions;
    }

    {
        std::stringstream css;
        css << "#version 460 core\n"
               "#extension GL_EXT_ray_tracing : require\n"
               "layout(location = 0) rayPayloadInEXT vec4 hitValue;\n"
               "void main()\n"
               "{\n"
               "  hitValue = vec4(0.0,0.0,0.0,1.0);\n"
               "}\n";

        programCollection.glslSources.add("miss_depth")
            << glu::MissSource(updateRayTracingGLSL(css.str())) << buildOptions;
    }
}

TestInstance *RayTracingASBasicTestCase::createInstance(Context &context) const
{
    return new RayTracingASBasicTestInstance(context, m_data);
}

RayTracingASFuncArgTestCase::RayTracingASFuncArgTestCase(tcu::TestContext &context, const char *name,
                                                         const TestParams &data)
    : RayTracingASBasicTestCase(context, name, data)
{
}

void RayTracingASFuncArgTestCase::initPrograms(SourceCollections &programCollection) const
{
    const vk::ShaderBuildOptions buildOptions(programCollection.usedVulkanVersion, vk::SPIRV_VERSION_1_4, 0u, true);
    const vk::SpirVAsmBuildOptions spvBuildOptions(programCollection.usedVulkanVersion, vk::SPIRV_VERSION_1_4, true);

    {
        // The SPIR-V assembly below is based on the following GLSL code. Some
        // modifications have been made to make traceRaysBottomWrapper take a bare
        // acceleration structure as its argument instead of a pointer to it, so we can
        // test passing a pointer and a bare value in the same test.
        //
        //    #version 460 core
        //    #extension GL_EXT_ray_tracing : require
        // layout(location = 0) rayPayloadEXT vec4 hitValue;
        // layout(r32f, set = 0, binding = 0) uniform image2D result;
        // layout(set = 0, binding = 1) uniform accelerationStructureEXT topLevelAS;
        //
        //    void traceRaysBottomWrapper(
        //      accelerationStructureEXT topLevel,
        //      uint rayFlags,
        //      uint cullMask,
        //      uint sbtRecordOffset,
        //      uint sbtRecordStride,
        //      uint missIndex,
        //      vec3 origin,
        //      float Tmin,
        //      vec3 direction,
        //      float Tmax)
        //    {
        //   traceRayEXT(topLevel, rayFlags, cullMask, sbtRecordOffset, sbtRecordStride, missIndex, origin, Tmin, direction, Tmax, 0);
        //    }
        //
        //    void traceRaysTopWrapper(
        //      accelerationStructureEXT topLevel,
        //      uint rayFlags,
        //      uint cullMask,
        //      uint sbtRecordOffset,
        //      uint sbtRecordStride,
        //      uint missIndex,
        //      vec3 origin,
        //      float Tmin,
        //      vec3 direction,
        //      float Tmax)
        //    {
        //   traceRaysBottomWrapper(topLevel, rayFlags, cullMask, sbtRecordOffset, sbtRecordStride, missIndex, origin, Tmin, direction, Tmax);
        //    }
        //
        //    vec3 calculateOrigin(vec3 zeroOrigin, vec3 xAxis, vec3 yAxis)
        //    {
        //   return zeroOrigin + (float(gl_LaunchIDEXT.x)/float(gl_LaunchSizeEXT.x-1)) * xAxis + (float(gl_LaunchIDEXT.y)/float(gl_LaunchSizeEXT.y-1)) * yAxis;
        //    }
        //
        //    void main()
        //    {
        //   float tmin      = 0.0;
        //   float tmax      = 2.0;
        //   vec3  origin    = calculateOrigin( vec3(0.1,0.1,1.0), vec3(0.2,0.0,0.0), vec3(0.0,0.2,0.0) );
        //   vec3  direction = vec3(0.0,0.0,-1.0);
        //   hitValue        = vec4(0.0,0.0,0.0,0.0);
        //   traceRaysTopWrapper(topLevelAS, 0, 0xFF, 0, 0, 0, origin, tmin, direction, tmax);
        //   imageStore(result, ivec2(gl_LaunchIDEXT.xy), hitValue);
        //    }

        std::ostringstream rgen;
        rgen
            << "; SPIR-V\n"
            << "; Version: 1.4\n"
            << "; Generator: Khronos Glslang Reference Front End; 10\n"
            << "; Bound: 156\n"
            << "; Schema: 0\n"
            << "OpCapability RayTracingKHR\n"
            << "OpExtension \"SPV_KHR_ray_tracing\"\n"
            << "%1 = OpExtInstImport \"GLSL.std.450\"\n"
            << "OpMemoryModel Logical GLSL450\n"
            << "OpEntryPoint RayGenerationKHR %4 \"main\" %59 %82 %88 %130 %148\n"
            << "OpDecorate %59 Location 0\n"
            << "OpDecorate %82 BuiltIn LaunchIdKHR\n"
            << "OpDecorate %88 BuiltIn LaunchSizeKHR\n"
            << "OpDecorate %130 DescriptorSet 0\n"
            << "OpDecorate %130 Binding 1\n"
            << "OpDecorate %148 DescriptorSet 0\n"
            << "OpDecorate %148 Binding 0\n"
            << "%2 = OpTypeVoid\n"
            << "%3 = OpTypeFunction %2\n"

            // This is the bare type.
            << "%6 = OpTypeAccelerationStructureKHR\n"

            // This is the pointer type.
            << "%7 = OpTypePointer UniformConstant %6\n"

            << "%8 = OpTypeInt 32 0\n"
            << "%9 = OpTypePointer Function %8\n"
            << "%10 = OpTypeFloat 32\n"
            << "%11 = OpTypeVector %10 3\n"
            << "%12 = OpTypePointer Function %11\n"
            << "%13 = OpTypePointer Function %10\n"

            // This is the type for traceRaysTopWrapper and also the original traceRaysBottomWrapper.
            << "%14 = OpTypeFunction %2 %7 %9 %9 %9 %9 %9 %12 %13 %12 %13\n"

            // This is the modified type to take a bare AS as the first argument, for the modified version of traceRaysBottomWrapper.
            << "%14b = OpTypeFunction %2 %6 %9 %9 %9 %9 %9 %12 %13 %12 %13\n"

            << "%39 = OpTypeFunction %11 %12 %12 %12\n"
            << "%55 = OpTypeInt 32 1\n"
            << "%56 = OpConstant %55 0\n"
            << "%57 = OpTypeVector %10 4\n"
            << "%58 = OpTypePointer RayPayloadKHR %57\n"
            << "%59 = OpVariable %58 RayPayloadKHR\n"
            << "%80 = OpTypeVector %8 3\n"
            << "%81 = OpTypePointer Input %80\n"
            << "%82 = OpVariable %81 Input\n"
            << "%83 = OpConstant %8 0\n"
            << "%84 = OpTypePointer Input %8\n"
            << "%88 = OpVariable %81 Input\n"
            << "%91 = OpConstant %8 1\n"
            << "%112 = OpConstant %10 0\n"
            << "%114 = OpConstant %10 2\n"
            << "%116 = OpConstant %10 0.100000001\n"
            << "%117 = OpConstant %10 1\n"
            << "%118 = OpConstantComposite %11 %116 %116 %117\n"
            << "%119 = OpConstant %10 0.200000003\n"
            << "%120 = OpConstantComposite %11 %119 %112 %112\n"
            << "%121 = OpConstantComposite %11 %112 %119 %112\n"
            << "%127 = OpConstant %10 -1\n"
            << "%128 = OpConstantComposite %11 %112 %112 %127\n"
            << "%129 = OpConstantComposite %57 %112 %112 %112 %112\n"
            << "%130 = OpVariable %7 UniformConstant\n"
            << "%131 = OpConstant %8 255\n"
            << "%146 = OpTypeImage %10 2D 0 0 0 2 R32f\n"
            << "%147 = OpTypePointer UniformConstant %146\n"
            << "%148 = OpVariable %147 UniformConstant\n"
            << "%150 = OpTypeVector %8 2\n"
            << "%153 = OpTypeVector %55 2\n"

            // This is main().
            << "%4 = OpFunction %2 None %3\n"
            << "%5 = OpLabel\n"
            << "%111 = OpVariable %13 Function\n"
            << "%113 = OpVariable %13 Function\n"
            << "%115 = OpVariable %12 Function\n"
            << "%122 = OpVariable %12 Function\n"
            << "%123 = OpVariable %12 Function\n"
            << "%124 = OpVariable %12 Function\n"
            << "%126 = OpVariable %12 Function\n"
            << "%132 = OpVariable %9 Function\n"
            << "%133 = OpVariable %9 Function\n"
            << "%134 = OpVariable %9 Function\n"
            << "%135 = OpVariable %9 Function\n"
            << "%136 = OpVariable %9 Function\n"
            << "%137 = OpVariable %12 Function\n"
            << "%139 = OpVariable %13 Function\n"
            << "%141 = OpVariable %12 Function\n"
            << "%143 = OpVariable %13 Function\n"
            << "OpStore %111 %112\n"
            << "OpStore %113 %114\n"
            << "OpStore %122 %118\n"
            << "OpStore %123 %120\n"
            << "OpStore %124 %121\n"
            << "%125 = OpFunctionCall %11 %43 %122 %123 %124\n"
            << "OpStore %115 %125\n"
            << "OpStore %126 %128\n"
            << "OpStore %59 %129\n"
            << "OpStore %132 %83\n"
            << "OpStore %133 %131\n"
            << "OpStore %134 %83\n"
            << "OpStore %135 %83\n"
            << "OpStore %136 %83\n"
            << "%138 = OpLoad %11 %115\n"
            << "OpStore %137 %138\n"
            << "%140 = OpLoad %10 %111\n"
            << "OpStore %139 %140\n"
            << "%142 = OpLoad %11 %126\n"
            << "OpStore %141 %142\n"
            << "%144 = OpLoad %10 %113\n"
            << "OpStore %143 %144\n"
            << "%145 = OpFunctionCall %2 %37 %130 %132 %133 %134 %135 %136 %137 %139 %141 %143\n"
            << "%149 = OpLoad %146 %148\n"
            << "%151 = OpLoad %80 %82\n"
            << "%152 = OpVectorShuffle %150 %151 %151 0 1\n"
            << "%154 = OpBitcast %153 %152\n"
            << "%155 = OpLoad %57 %59\n"
            << "OpImageWrite %149 %154 %155\n"
            << "OpReturn\n"
            << "OpFunctionEnd\n"

            // This is traceRaysBottomWrapper, doing the OpTraceRayKHR call.
            // We have modified the type so it takes a bare AS as the first argument.
            // %25 = OpFunction %2 None %14
            << "%25 = OpFunction %2 None %14b\n"

            // Also the type of the first argument here.
            // %15 = OpFunctionParameter %7
            << "%15 = OpFunctionParameter %6\n"

            << "%16 = OpFunctionParameter %9\n"
            << "%17 = OpFunctionParameter %9\n"
            << "%18 = OpFunctionParameter %9\n"
            << "%19 = OpFunctionParameter %9\n"
            << "%20 = OpFunctionParameter %9\n"
            << "%21 = OpFunctionParameter %12\n"
            << "%22 = OpFunctionParameter %13\n"
            << "%23 = OpFunctionParameter %12\n"
            << "%24 = OpFunctionParameter %13\n"
            << "%26 = OpLabel\n"

            // We no longer need to dereference the pointer here.
            // %45 = OpLoad %6 %15

            << "%46 = OpLoad %8 %16\n"
            << "%47 = OpLoad %8 %17\n"
            << "%48 = OpLoad %8 %18\n"
            << "%49 = OpLoad %8 %19\n"
            << "%50 = OpLoad %8 %20\n"
            << "%51 = OpLoad %11 %21\n"
            << "%52 = OpLoad %10 %22\n"
            << "%53 = OpLoad %11 %23\n"
            << "%54 = OpLoad %10 %24\n"

            // And we can use the first argument here directly.
            // OpTraceRayKHR %45 %46 %47 %48 %49 %50 %51 %52 %53 %54 %59
            << "OpTraceRayKHR %15 %46 %47 %48 %49 %50 %51 %52 %53 %54 %59\n"

            << "OpReturn\n"
            << "OpFunctionEnd\n"

            // This is traceRaysTopWrapper, which calls traceRaysBottomWrapper.
            << "%37 = OpFunction %2 None %14\n"

            // First argument, pointer to AS.
            << "%27 = OpFunctionParameter %7\n"

            << "%28 = OpFunctionParameter %9\n"
            << "%29 = OpFunctionParameter %9\n"
            << "%30 = OpFunctionParameter %9\n"
            << "%31 = OpFunctionParameter %9\n"
            << "%32 = OpFunctionParameter %9\n"
            << "%33 = OpFunctionParameter %12\n"
            << "%34 = OpFunctionParameter %13\n"
            << "%35 = OpFunctionParameter %12\n"
            << "%36 = OpFunctionParameter %13\n"
            << "%38 = OpLabel\n"
            << "%60 = OpVariable %9 Function\n"
            << "%62 = OpVariable %9 Function\n"
            << "%64 = OpVariable %9 Function\n"
            << "%66 = OpVariable %9 Function\n"
            << "%68 = OpVariable %9 Function\n"
            << "%70 = OpVariable %12 Function\n"
            << "%72 = OpVariable %13 Function\n"
            << "%74 = OpVariable %12 Function\n"
            << "%76 = OpVariable %13 Function\n"

            // Dereference the pointer to pass the AS as the first argument.
            << "%27b = OpLoad %6 %27\n"

            << "%61 = OpLoad %8 %28\n"
            << "OpStore %60 %61\n"
            << "%63 = OpLoad %8 %29\n"
            << "OpStore %62 %63\n"
            << "%65 = OpLoad %8 %30\n"
            << "OpStore %64 %65\n"
            << "%67 = OpLoad %8 %31\n"
            << "OpStore %66 %67\n"
            << "%69 = OpLoad %8 %32\n"
            << "OpStore %68 %69\n"
            << "%71 = OpLoad %11 %33\n"
            << "OpStore %70 %71\n"
            << "%73 = OpLoad %10 %34\n"
            << "OpStore %72 %73\n"
            << "%75 = OpLoad %11 %35\n"
            << "OpStore %74 %75\n"
            << "%77 = OpLoad %10 %36\n"
            << "OpStore %76 %77\n"

            // %2 is void, %25 is traceRaysBottomWrapper and %27 was the first argument.
            // We need to pass the loaded AS instead.
            // %78 = OpFunctionCall %2 %25 %27 %60 %62 %64 %66 %68 %70 %72 %74 %76
            << "%78 = OpFunctionCall %2 %25 %27b %60 %62 %64 %66 %68 %70 %72 %74 %76\n"

            << "OpReturn\n"
            << "OpFunctionEnd\n"

            // This is calculateOrigin().
            << "%43 = OpFunction %11 None %39\n"
            << "%40 = OpFunctionParameter %12\n"
            << "%41 = OpFunctionParameter %12\n"
            << "%42 = OpFunctionParameter %12\n"
            << "%44 = OpLabel\n"
            << "%79 = OpLoad %11 %40\n"
            << "%85 = OpAccessChain %84 %82 %83\n"
            << "%86 = OpLoad %8 %85\n"
            << "%87 = OpConvertUToF %10 %86\n"
            << "%89 = OpAccessChain %84 %88 %83\n"
            << "%90 = OpLoad %8 %89\n"
            << "%92 = OpISub %8 %90 %91\n"
            << "%93 = OpConvertUToF %10 %92\n"
            << "%94 = OpFDiv %10 %87 %93\n"
            << "%95 = OpLoad %11 %41\n"
            << "%96 = OpVectorTimesScalar %11 %95 %94\n"
            << "%97 = OpFAdd %11 %79 %96\n"
            << "%98 = OpAccessChain %84 %82 %91\n"
            << "%99 = OpLoad %8 %98\n"
            << "%100 = OpConvertUToF %10 %99\n"
            << "%101 = OpAccessChain %84 %88 %91\n"
            << "%102 = OpLoad %8 %101\n"
            << "%103 = OpISub %8 %102 %91\n"
            << "%104 = OpConvertUToF %10 %103\n"
            << "%105 = OpFDiv %10 %100 %104\n"
            << "%106 = OpLoad %11 %42\n"
            << "%107 = OpVectorTimesScalar %11 %106 %105\n"
            << "%108 = OpFAdd %11 %97 %107\n"
            << "OpReturnValue %108\n"
            << "OpFunctionEnd\n";

        programCollection.spirvAsmSources.add("rgen_depth") << spvBuildOptions << rgen.str();
    }

    // chit_depth and miss_depth below have been left untouched.

    {
        std::stringstream css;
        css << "#version 460 core\n"
               "#extension GL_EXT_ray_tracing : require\n"
               "layout(location = 0) rayPayloadInEXT vec4 hitValue;\n"
               "void main()\n"
               "{\n"
               "  hitValue = vec4(gl_RayTmaxEXT,0.0,0.0,1.0);\n"
               "}\n";

        programCollection.glslSources.add("chit_depth")
            << glu::ClosestHitSource(updateRayTracingGLSL(css.str())) << buildOptions;
    }

    {
        std::stringstream css;
        css << "#version 460 core\n"
               "#extension GL_EXT_ray_tracing : require\n"
               "layout(location = 0) rayPayloadInEXT vec4 hitValue;\n"
               "void main()\n"
               "{\n"
               "  hitValue = vec4(0.0,0.0,0.0,1.0);\n"
               "}\n";

        programCollection.glslSources.add("miss_depth")
            << glu::MissSource(updateRayTracingGLSL(css.str())) << buildOptions;
    }
}

RayTracingASBasicTestInstance::RayTracingASBasicTestInstance(Context &context, const TestParams &data)
    : vkt::TestInstance(context)
    , m_data(data)
{
}

TestInstance *RayTracingASComplexGeometryTestCase::createInstance(Context &context) const
{
    return new RayTracingASBasicTestInstance(context, m_data);
}

de::MovePtr<BufferWithMemory> RayTracingASBasicTestInstance::runTest(const uint32_t workerThreadsCount)
{
    const InstanceInterface &vki            = m_context.getInstanceInterface();
    const DeviceInterface &vkd              = m_context.getDeviceInterface();
    const VkDevice device                   = m_context.getDevice();
    const VkPhysicalDevice physicalDevice   = m_context.getPhysicalDevice();
    const uint32_t queueFamilyIndex         = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue                     = m_context.getUniversalQueue();
    Allocator &allocator                    = m_context.getDefaultAllocator();
    const uint32_t pixelCount               = m_data.width * m_data.height;
    const uint32_t shaderGroupHandleSize    = getShaderGroupSize(vki, physicalDevice);
    const uint32_t shaderGroupBaseAlignment = getShaderGroupBaseAlignment(vki, physicalDevice);
    const bool htCopy                       = (workerThreadsCount != 0) && (m_data.operationType == OP_COPY);
    const bool htSerialize                  = (workerThreadsCount != 0) && (m_data.operationType == OP_SERIALIZE);

    const Move<VkDescriptorSetLayout> descriptorSetLayout =
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, ALL_RAY_TRACING_STAGES)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, ALL_RAY_TRACING_STAGES)
            .build(vkd, device);
    const Move<VkDescriptorPool> descriptorPool =
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
            .addType(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
            .build(vkd, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
    const Move<VkDescriptorSet> descriptorSet   = makeDescriptorSet(vkd, device, *descriptorPool, *descriptorSetLayout);
    const Move<VkPipelineLayout> pipelineLayout = makePipelineLayout(vkd, device, descriptorSetLayout.get());

    de::MovePtr<RayTracingPipeline> rayTracingPipeline = de::newMovePtr<RayTracingPipeline>();
    m_data.testConfiguration->initRayTracingShaders(rayTracingPipeline, m_context, m_data);
    Move<VkPipeline> pipeline = rayTracingPipeline->createPipeline(vkd, device, *pipelineLayout);

    de::MovePtr<BufferWithMemory> raygenShaderBindingTable;
    de::MovePtr<BufferWithMemory> hitShaderBindingTable;
    de::MovePtr<BufferWithMemory> missShaderBindingTable;
    m_data.testConfiguration->initShaderBindingTables(
        rayTracingPipeline, m_context, m_data, *pipeline, shaderGroupHandleSize, shaderGroupBaseAlignment,
        raygenShaderBindingTable, hitShaderBindingTable, missShaderBindingTable);

    const VkStridedDeviceAddressRegionKHR raygenShaderBindingTableRegion =
        makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, raygenShaderBindingTable->get(), 0),
                                          shaderGroupHandleSize, shaderGroupHandleSize);
    const VkStridedDeviceAddressRegionKHR missShaderBindingTableRegion =
        makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, missShaderBindingTable->get(), 0),
                                          shaderGroupHandleSize, shaderGroupHandleSize);
    const VkStridedDeviceAddressRegionKHR hitShaderBindingTableRegion =
        makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, hitShaderBindingTable->get(), 0),
                                          shaderGroupHandleSize, shaderGroupHandleSize);
    const VkStridedDeviceAddressRegionKHR callableShaderBindingTableRegion = makeStridedDeviceAddressRegionKHR(0, 0, 0);

    const VkFormat imageFormat              = m_data.testConfiguration->getResultImageFormat();
    const VkImageCreateInfo imageCreateInfo = makeImageCreateInfo(m_data.width, m_data.height, imageFormat);
    const VkImageSubresourceRange imageSubresourceRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0, 1u);
    const de::MovePtr<ImageWithMemory> image = de::MovePtr<ImageWithMemory>(
        new ImageWithMemory(vkd, device, allocator, imageCreateInfo, MemoryRequirement::Any));
    const Move<VkImageView> imageView =
        makeImageView(vkd, device, **image, VK_IMAGE_VIEW_TYPE_2D, imageFormat, imageSubresourceRange);

    const VkBufferCreateInfo resultBufferCreateInfo = makeBufferCreateInfo(
        pixelCount * m_data.testConfiguration->getResultImageFormatSize(), VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    const VkImageSubresourceLayers resultBufferImageSubresourceLayers =
        makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const VkBufferImageCopy resultBufferImageRegion =
        makeBufferImageCopy(makeExtent3D(m_data.width, m_data.height, 1u), resultBufferImageSubresourceLayers);
    de::MovePtr<BufferWithMemory> resultBuffer = de::MovePtr<BufferWithMemory>(
        new BufferWithMemory(vkd, device, allocator, resultBufferCreateInfo, MemoryRequirement::HostVisible));

    const VkDescriptorImageInfo descriptorImageInfo =
        makeDescriptorImageInfo(VK_NULL_HANDLE, *imageView, VK_IMAGE_LAYOUT_GENERAL);

    const Move<VkCommandPool> cmdPool = createCommandPool(vkd, device, 0, queueFamilyIndex);
    const Move<VkCommandBuffer> cmdBuffer =
        allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> bottomLevelAccelerationStructures;
    de::MovePtr<TopLevelAccelerationStructure> topLevelAccelerationStructure;
    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> bottomLevelAccelerationStructureCopies;
    de::MovePtr<TopLevelAccelerationStructure> topLevelAccelerationStructureCopy;
    std::vector<de::SharedPtr<SerialStorage>> bottomSerialized;
    std::vector<de::SharedPtr<SerialStorage>> topSerialized;
    std::vector<VkDeviceSize> accelerationCompactedSizes;
    std::vector<VkDeviceSize> accelerationSerialSizes;
    Move<VkQueryPool> m_queryPoolCompact;
    Move<VkQueryPool> m_queryPoolSerial;

    beginCommandBuffer(vkd, *cmdBuffer, 0u);
    {
        const VkImageMemoryBarrier preImageBarrier =
            makeImageMemoryBarrier(0u, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, **image, imageSubresourceRange);
        cmdPipelineImageMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                      VK_PIPELINE_STAGE_TRANSFER_BIT, &preImageBarrier);
        const VkClearValue clearValue = m_data.testConfiguration->getClearValue();
        vkd.cmdClearColorImage(*cmdBuffer, **image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearValue.color, 1,
                               &imageSubresourceRange);
        const VkImageMemoryBarrier postImageBarrier = makeImageMemoryBarrier(
            VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, **image, imageSubresourceRange);
        cmdPipelineImageMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                      VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, &postImageBarrier);

        // build bottom level acceleration structures and their copies ( only when we are testing copying bottom level acceleration structures )
        bool bottomCompact = m_data.operationType == OP_COMPACT && m_data.operationTarget == OT_BOTTOM_ACCELERATION;
        bool bottomSerial  = m_data.operationType == OP_SERIALIZE && m_data.operationTarget == OT_BOTTOM_ACCELERATION;
        const bool buildWithoutGeom   = (m_data.emptyASCase == EmptyAccelerationStructureCase::NO_GEOMETRIES_BOTTOM);
        const bool bottomNoPrimitives = (m_data.emptyASCase == EmptyAccelerationStructureCase::NO_PRIMITIVES_BOTTOM);
        const bool topNoPrimitives    = (m_data.emptyASCase == EmptyAccelerationStructureCase::NO_PRIMITIVES_TOP);
        const bool inactiveInstances  = (m_data.emptyASCase == EmptyAccelerationStructureCase::INACTIVE_INSTANCES);
        bottomLevelAccelerationStructures =
            m_data.testConfiguration->initBottomAccelerationStructures(m_context, m_data);
        VkBuildAccelerationStructureFlagsKHR allowCompactionFlag =
            VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
        VkBuildAccelerationStructureFlagsKHR emptyCompactionFlag = VkBuildAccelerationStructureFlagsKHR(0);
        VkBuildAccelerationStructureFlagsKHR bottomCompactFlags =
            (bottomCompact ? allowCompactionFlag : emptyCompactionFlag);
        VkBuildAccelerationStructureFlagsKHR bottomBuildFlags = m_data.buildFlags | bottomCompactFlags;
        std::vector<VkAccelerationStructureKHR> accelerationStructureHandles;
        std::vector<VkDeviceSize> bottomBlasCompactSize;
        std::vector<VkDeviceSize> bottomBlasSerialSize;

        AccelerationStructBufferProperties bufferProps;
        bufferProps.props.residency = m_data.resResidency;
        bufferProps.props.queue =
            m_data.resResidency != ResourceResidency::TRADITIONAL ? m_context.getSparseQueue() : VK_NULL_HANDLE;

        for (auto &blas : bottomLevelAccelerationStructures)
        {
            blas->setBuildType(m_data.buildType);
            blas->setBuildFlags(bottomBuildFlags);
            blas->setUseArrayOfPointers(m_data.bottomUsesAOP);
            blas->setCreateGeneric(m_data.bottomGeneric);
            blas->setCreationBufferUnbounded(m_data.bottomUnboundedCreation);
            blas->setBuildWithoutGeometries(buildWithoutGeom);
            blas->setBuildWithoutPrimitives(bottomNoPrimitives);
            blas->createAndBuild(vkd, device, *cmdBuffer, allocator, bufferProps);
            accelerationStructureHandles.push_back(*(blas->getPtr()));
        }

        if (m_data.operationType == OP_COMPACT)
        {
            uint32_t queryCount = (m_data.operationTarget == OT_BOTTOM_ACCELERATION) ?
                                      uint32_t(bottomLevelAccelerationStructures.size()) :
                                      1u;
            if (m_data.buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
                m_queryPoolCompact =
                    makeQueryPool(vkd, device, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, queryCount);
            if (m_data.operationTarget == OT_BOTTOM_ACCELERATION)
                queryAccelerationStructureSize(
                    vkd, device, *cmdBuffer, accelerationStructureHandles, m_data.buildType, m_queryPoolCompact.get(),
                    VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, 0u, bottomBlasCompactSize);
        }
        if (m_data.operationType == OP_SERIALIZE)
        {
            uint32_t queryCount = (m_data.operationTarget == OT_BOTTOM_ACCELERATION) ?
                                      uint32_t(bottomLevelAccelerationStructures.size()) :
                                      1u;
            if (m_data.buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
                m_queryPoolSerial =
                    makeQueryPool(vkd, device, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR, queryCount);
            if (m_data.operationTarget == OT_BOTTOM_ACCELERATION)
                queryAccelerationStructureSize(
                    vkd, device, *cmdBuffer, accelerationStructureHandles, m_data.buildType, m_queryPoolSerial.get(),
                    VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR, 0u, bottomBlasSerialSize);
        }

        // if AS is built on GPU and we are planning to make a compact copy of it or serialize / deserialize it - we have to have download query results to CPU
        if ((m_data.buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR) && (bottomCompact || bottomSerial))
        {
            endCommandBuffer(vkd, *cmdBuffer);

            submitCommandsAndWait(vkd, device, queue, cmdBuffer.get());

            if (bottomCompact)
                VK_CHECK(vkd.getQueryPoolResults(
                    device, *m_queryPoolCompact, 0u, uint32_t(bottomBlasCompactSize.size()),
                    sizeof(VkDeviceSize) * bottomBlasCompactSize.size(), bottomBlasCompactSize.data(),
                    sizeof(VkDeviceSize), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
            if (bottomSerial)
                VK_CHECK(vkd.getQueryPoolResults(device, *m_queryPoolSerial, 0u, uint32_t(bottomBlasSerialSize.size()),
                                                 sizeof(VkDeviceSize) * bottomBlasSerialSize.size(),
                                                 bottomBlasSerialSize.data(), sizeof(VkDeviceSize),
                                                 VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));

            vkd.resetCommandPool(device, *cmdPool, VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT);
            beginCommandBuffer(vkd, *cmdBuffer, 0u);
        }

        auto bottomLevelAccelerationStructuresPtr = &bottomLevelAccelerationStructures;
        if (m_data.operationType != OP_NONE && m_data.operationTarget == OT_BOTTOM_ACCELERATION)
        {
            switch (m_data.operationType)
            {
            case OP_COPY:
            {
                for (size_t i = 0; i < bottomLevelAccelerationStructures.size(); ++i)
                {
                    de::MovePtr<BottomLevelAccelerationStructure> asCopy = makeBottomLevelAccelerationStructure();
                    asCopy->setDeferredOperation(htCopy, workerThreadsCount);
                    asCopy->setBuildType(m_data.buildType);
                    asCopy->setBuildFlags(m_data.buildFlags);
                    asCopy->setUseArrayOfPointers(m_data.bottomUsesAOP);
                    asCopy->setCreateGeneric(m_data.bottomGeneric);
                    asCopy->setCreationBufferUnbounded(m_data.bottomUnboundedCreation);
                    asCopy->setBuildWithoutGeometries(buildWithoutGeom);
                    asCopy->setBuildWithoutPrimitives(bottomNoPrimitives);
                    asCopy->createAndCopyFrom(vkd, device, *cmdBuffer, allocator, bufferProps,
                                              bottomLevelAccelerationStructures[i].get(), 0u, 0u);
                    bottomLevelAccelerationStructureCopies.push_back(
                        de::SharedPtr<BottomLevelAccelerationStructure>(asCopy.release()));
                }
                break;
            }
            case OP_COMPACT:
            {
                for (size_t i = 0; i < bottomLevelAccelerationStructures.size(); ++i)
                {
                    de::MovePtr<BottomLevelAccelerationStructure> asCopy = makeBottomLevelAccelerationStructure();
                    asCopy->setBuildType(m_data.buildType);
                    asCopy->setBuildFlags(m_data.buildFlags);
                    asCopy->setUseArrayOfPointers(m_data.bottomUsesAOP);
                    asCopy->setCreateGeneric(m_data.bottomGeneric);
                    asCopy->setCreationBufferUnbounded(m_data.bottomUnboundedCreation);
                    asCopy->setBuildWithoutGeometries(buildWithoutGeom);
                    asCopy->setBuildWithoutPrimitives(bottomNoPrimitives);
                    asCopy->createAndCopyFrom(vkd, device, *cmdBuffer, allocator, bufferProps,
                                              bottomLevelAccelerationStructures[i].get(), bottomBlasCompactSize[i], 0u);
                    bottomLevelAccelerationStructureCopies.push_back(
                        de::SharedPtr<BottomLevelAccelerationStructure>(asCopy.release()));
                }
                break;
            }
            case OP_SERIALIZE:
            {
                //bottomLevelAccelerationStructureCopies = m_data.testConfiguration->initBottomAccelerationStructures(m_context, m_data);
                for (size_t i = 0; i < bottomLevelAccelerationStructures.size(); ++i)
                {
                    de::SharedPtr<SerialStorage> storage(
                        new SerialStorage(vkd, device, allocator, m_data.buildType, bottomBlasSerialSize[i]));

                    bottomLevelAccelerationStructures[i]->setDeferredOperation(htSerialize, workerThreadsCount);
                    bottomLevelAccelerationStructures[i]->serialize(vkd, device, *cmdBuffer, storage.get());
                    bottomSerialized.push_back(storage);

                    if (m_data.buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
                    {
                        endCommandBuffer(vkd, *cmdBuffer);

                        submitCommandsAndWait(vkd, device, queue, cmdBuffer.get());

                        vkd.resetCommandPool(device, *cmdPool, VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT);
                        beginCommandBuffer(vkd, *cmdBuffer, 0u);
                    }

                    de::MovePtr<BottomLevelAccelerationStructure> asCopy = makeBottomLevelAccelerationStructure();
                    asCopy->setBuildType(m_data.buildType);
                    asCopy->setBuildFlags(m_data.buildFlags);
                    asCopy->setUseArrayOfPointers(m_data.bottomUsesAOP);
                    asCopy->setCreateGeneric(m_data.bottomGeneric);
                    asCopy->setCreationBufferUnbounded(m_data.bottomUnboundedCreation);
                    asCopy->setBuildWithoutGeometries(buildWithoutGeom);
                    asCopy->setBuildWithoutPrimitives(bottomNoPrimitives);
                    asCopy->setDeferredOperation(htSerialize, workerThreadsCount);
                    asCopy->createAndDeserializeFrom(vkd, device, *cmdBuffer, allocator, bufferProps, storage.get(),
                                                     0u);
                    bottomLevelAccelerationStructureCopies.push_back(
                        de::SharedPtr<BottomLevelAccelerationStructure>(asCopy.release()));
                }
                break;
            }
            default:
                DE_ASSERT(false);
            }
            bottomLevelAccelerationStructuresPtr = &bottomLevelAccelerationStructureCopies;
        }

        // build top level acceleration structures and their copies ( only when we are testing copying top level acceleration structures )
        bool topCompact = m_data.operationType == OP_COMPACT && m_data.operationTarget == OT_TOP_ACCELERATION;
        bool topSerial  = m_data.operationType == OP_SERIALIZE && m_data.operationTarget == OT_TOP_ACCELERATION;
        VkBuildAccelerationStructureFlagsKHR topCompactFlags = (topCompact ? allowCompactionFlag : emptyCompactionFlag);
        VkBuildAccelerationStructureFlagsKHR topBuildFlags   = m_data.buildFlags | topCompactFlags;
        std::vector<VkAccelerationStructureKHR> topLevelStructureHandles;
        std::vector<VkDeviceSize> topBlasCompactSize;
        std::vector<VkDeviceSize> topBlasSerialSize;

        topLevelAccelerationStructure = m_data.testConfiguration->initTopAccelerationStructure(
            m_context, m_data, *bottomLevelAccelerationStructuresPtr);
        topLevelAccelerationStructure->setBuildType(m_data.buildType);
        topLevelAccelerationStructure->setBuildFlags(topBuildFlags);
        topLevelAccelerationStructure->setBuildWithoutPrimitives(topNoPrimitives);
        topLevelAccelerationStructure->setUseArrayOfPointers(m_data.topUsesAOP);
        topLevelAccelerationStructure->setCreateGeneric(m_data.topGeneric);
        topLevelAccelerationStructure->setCreationBufferUnbounded(m_data.topUnboundedCreation);
        topLevelAccelerationStructure->setInactiveInstances(inactiveInstances);
        topLevelAccelerationStructure->createAndBuild(vkd, device, *cmdBuffer, allocator, bufferProps);
        topLevelStructureHandles.push_back(*(topLevelAccelerationStructure->getPtr()));

        if (topCompact)
            queryAccelerationStructureSize(
                vkd, device, *cmdBuffer, topLevelStructureHandles, m_data.buildType, m_queryPoolCompact.get(),
                VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, 0u, topBlasCompactSize);
        if (topSerial)
            queryAccelerationStructureSize(
                vkd, device, *cmdBuffer, topLevelStructureHandles, m_data.buildType, m_queryPoolSerial.get(),
                VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR, 0u, topBlasSerialSize);

        // if AS is built on GPU and we are planning to make a compact copy of it or serialize / deserialize it - we have to have download query results to CPU
        if ((m_data.buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR) && (topCompact || topSerial))
        {
            endCommandBuffer(vkd, *cmdBuffer);

            submitCommandsAndWait(vkd, device, queue, cmdBuffer.get());

            if (topCompact)
                VK_CHECK(vkd.getQueryPoolResults(device, *m_queryPoolCompact, 0u, uint32_t(topBlasCompactSize.size()),
                                                 sizeof(VkDeviceSize) * topBlasCompactSize.size(),
                                                 topBlasCompactSize.data(), sizeof(VkDeviceSize),
                                                 VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
            if (topSerial)
                VK_CHECK(vkd.getQueryPoolResults(device, *m_queryPoolSerial, 0u, uint32_t(topBlasSerialSize.size()),
                                                 sizeof(VkDeviceSize) * topBlasSerialSize.size(),
                                                 topBlasSerialSize.data(), sizeof(VkDeviceSize),
                                                 VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));

            vkd.resetCommandPool(device, *cmdPool, VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT);
            beginCommandBuffer(vkd, *cmdBuffer, 0u);
        }

        const TopLevelAccelerationStructure *topLevelRayTracedPtr = topLevelAccelerationStructure.get();
        if (m_data.operationType != OP_NONE && m_data.operationTarget == OT_TOP_ACCELERATION)
        {
            switch (m_data.operationType)
            {
            case OP_COPY:
            {
                topLevelAccelerationStructureCopy = makeTopLevelAccelerationStructure();
                topLevelAccelerationStructureCopy->setDeferredOperation(htCopy, workerThreadsCount);
                topLevelAccelerationStructureCopy->setBuildType(m_data.buildType);
                topLevelAccelerationStructureCopy->setBuildFlags(m_data.buildFlags);
                topLevelAccelerationStructureCopy->setBuildWithoutPrimitives(topNoPrimitives);
                topLevelAccelerationStructureCopy->setInactiveInstances(inactiveInstances);
                topLevelAccelerationStructureCopy->setUseArrayOfPointers(m_data.topUsesAOP);
                topLevelAccelerationStructureCopy->setCreateGeneric(m_data.topGeneric);
                topLevelAccelerationStructureCopy->setCreationBufferUnbounded(m_data.topUnboundedCreation);
                topLevelAccelerationStructureCopy->createAndCopyFrom(vkd, device, *cmdBuffer, allocator, bufferProps,
                                                                     topLevelAccelerationStructure.get(), 0u, 0u);
                break;
            }
            case OP_COMPACT:
            {
                topLevelAccelerationStructureCopy = makeTopLevelAccelerationStructure();
                topLevelAccelerationStructureCopy->setBuildType(m_data.buildType);
                topLevelAccelerationStructureCopy->setBuildFlags(m_data.buildFlags);
                topLevelAccelerationStructureCopy->setBuildWithoutPrimitives(topNoPrimitives);
                topLevelAccelerationStructureCopy->setInactiveInstances(inactiveInstances);
                topLevelAccelerationStructureCopy->setUseArrayOfPointers(m_data.topUsesAOP);
                topLevelAccelerationStructureCopy->setCreateGeneric(m_data.topGeneric);
                topLevelAccelerationStructureCopy->setCreationBufferUnbounded(m_data.topUnboundedCreation);
                topLevelAccelerationStructureCopy->createAndCopyFrom(vkd, device, *cmdBuffer, allocator, bufferProps,
                                                                     topLevelAccelerationStructure.get(),
                                                                     topBlasCompactSize[0], 0u);
                break;
            }
            case OP_SERIALIZE:
            {
                de::SharedPtr<SerialStorage> storage = de::SharedPtr<SerialStorage>(
                    new SerialStorage(vkd, device, allocator, m_data.buildType, topBlasSerialSize[0]));

                topLevelAccelerationStructure->setDeferredOperation(htSerialize, workerThreadsCount);
                topLevelAccelerationStructure->serialize(vkd, device, *cmdBuffer, storage.get());
                topSerialized.push_back(storage);

                if (m_data.buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
                {
                    endCommandBuffer(vkd, *cmdBuffer);

                    submitCommandsAndWait(vkd, device, queue, cmdBuffer.get());

                    vkd.resetCommandPool(device, *cmdPool, VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT);
                    beginCommandBuffer(vkd, *cmdBuffer, 0u);
                }

                topLevelAccelerationStructureCopy = makeTopLevelAccelerationStructure();
                topLevelAccelerationStructureCopy->setBuildType(m_data.buildType);
                topLevelAccelerationStructureCopy->setBuildFlags(m_data.buildFlags);
                topLevelAccelerationStructureCopy->setBuildWithoutPrimitives(topNoPrimitives);
                topLevelAccelerationStructureCopy->setInactiveInstances(inactiveInstances);
                topLevelAccelerationStructureCopy->setUseArrayOfPointers(m_data.topUsesAOP);
                topLevelAccelerationStructureCopy->setCreateGeneric(m_data.topGeneric);
                topLevelAccelerationStructureCopy->setCreationBufferUnbounded(m_data.topUnboundedCreation);
                topLevelAccelerationStructureCopy->setDeferredOperation(htSerialize, workerThreadsCount);
                topLevelAccelerationStructureCopy->createAndDeserializeFrom(vkd, device, *cmdBuffer, allocator,
                                                                            bufferProps, storage.get(), 0u);
                break;
            }
            case OP_UPDATE:
            {
                topLevelAccelerationStructureCopy = m_data.testConfiguration->initTopAccelerationStructure(
                    m_context, m_data, *bottomLevelAccelerationStructuresPtr);
                topLevelAccelerationStructureCopy->setBuildFlags(m_data.buildFlags);
                topLevelAccelerationStructureCopy->create(vkd, device, allocator, bufferProps, 0u, 0u);
                // Update AS based on topLevelAccelerationStructure
                topLevelAccelerationStructureCopy->build(vkd, device, *cmdBuffer, topLevelAccelerationStructure.get());
                break;
            }
            case OP_UPDATE_IN_PLACE:
            {
                // Update in place
                topLevelAccelerationStructure->build(vkd, device, *cmdBuffer, topLevelAccelerationStructure.get());
                // Make a coppy
                topLevelAccelerationStructureCopy = makeTopLevelAccelerationStructure();
                topLevelAccelerationStructureCopy->setDeferredOperation(htCopy, workerThreadsCount);
                topLevelAccelerationStructureCopy->setBuildType(m_data.buildType);
                topLevelAccelerationStructureCopy->setBuildFlags(m_data.buildFlags);
                topLevelAccelerationStructureCopy->setBuildWithoutPrimitives(topNoPrimitives);
                topLevelAccelerationStructureCopy->setInactiveInstances(inactiveInstances);
                topLevelAccelerationStructureCopy->setUseArrayOfPointers(m_data.topUsesAOP);
                topLevelAccelerationStructureCopy->setCreateGeneric(m_data.topGeneric);
                topLevelAccelerationStructureCopy->createAndCopyFrom(vkd, device, *cmdBuffer, allocator, bufferProps,
                                                                     topLevelAccelerationStructure.get(), 0u, 0u);
                break;
            }
            case OP_UPDATE_UNINITIALIZED:
            {
                topLevelAccelerationStructureCopy = makeTopLevelAccelerationStructure();
                topLevelAccelerationStructureCopy->createAndCopyFrom(vkd, device, *cmdBuffer, allocator, bufferProps,
                                                                     topLevelAccelerationStructure.get(), 0u, 0u);
                break;
            }
            default:
                DE_ASSERT(false);
            }
            topLevelRayTracedPtr = topLevelAccelerationStructureCopy.get();
        }

        const VkMemoryBarrier preTraceMemoryBarrier =
            makeMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, &preTraceMemoryBarrier);

        VkWriteDescriptorSetAccelerationStructureKHR accelerationStructureWriteDescriptorSet = {
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, //  VkStructureType sType;
            nullptr,                                                           //  const void* pNext;
            1u,                                                                //  uint32_t accelerationStructureCount;
            topLevelRayTracedPtr->getPtr(), //  const VkAccelerationStructureKHR* pAccelerationStructures;
        };

        DescriptorSetUpdateBuilder()
            .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                         VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &descriptorImageInfo)
            .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u),
                         VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, &accelerationStructureWriteDescriptorSet)
            .update(vkd, device);

        vkd.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipelineLayout, 0, 1,
                                  &descriptorSet.get(), 0, nullptr);

        vkd.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipeline);

        cmdTraceRays(vkd, *cmdBuffer, &raygenShaderBindingTableRegion, &missShaderBindingTableRegion,
                     &hitShaderBindingTableRegion, &callableShaderBindingTableRegion, m_data.width, m_data.height, 1);

        const VkMemoryBarrier postTraceMemoryBarrier =
            makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        const VkMemoryBarrier postCopyMemoryBarrier =
            makeMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
        cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, &postTraceMemoryBarrier);

        vkd.cmdCopyImageToBuffer(*cmdBuffer, **image, VK_IMAGE_LAYOUT_GENERAL, **resultBuffer, 1u,
                                 &resultBufferImageRegion);

        cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                                 &postCopyMemoryBarrier);
    }
    endCommandBuffer(vkd, *cmdBuffer);

    submitCommandsAndWait(vkd, device, queue, cmdBuffer.get());

    invalidateMappedMemoryRange(vkd, device, resultBuffer->getAllocation().getMemory(),
                                resultBuffer->getAllocation().getOffset(),
                                pixelCount * m_data.testConfiguration->getResultImageFormatSize());

    return resultBuffer;
}

bool RayTracingASBasicTestInstance::iterateNoWorkers(void)
{
    // run test using arrays of pointers
    const de::MovePtr<BufferWithMemory> buffer = runTest(0);

    return m_data.testConfiguration->verifyImage(buffer.get(), m_context, m_data);
}

bool RayTracingASBasicTestInstance::iterateWithWorkers(void)
{
    de::MovePtr<BufferWithMemory> singleThreadBufferCPU = runTest(0);
    const bool singleThreadValidation =
        m_data.testConfiguration->verifyImage(singleThreadBufferCPU.get(), m_context, m_data);

    de::MovePtr<BufferWithMemory> multiThreadBufferCPU = runTest(m_data.workerThreadsCount);
    const bool multiThreadValidation =
        m_data.testConfiguration->verifyImage(multiThreadBufferCPU.get(), m_context, m_data);

    const uint32_t result = singleThreadValidation && multiThreadValidation;

    return result;
}

tcu::TestStatus RayTracingASBasicTestInstance::iterate(void)
{
    bool result;

    if (m_data.workerThreadsCount != 0)
        result = iterateWithWorkers();
    else
        result = iterateNoWorkers();

    if (result)
        return tcu::TestStatus::pass("Pass");
    else
        return tcu::TestStatus::fail("Fail");
}

// Tests dynamic indexing of acceleration structures
class RayTracingASDynamicIndexingTestCase : public TestCase
{
public:
    RayTracingASDynamicIndexingTestCase(tcu::TestContext &context, const char *name, ResourceResidency accStructRes);
    ~RayTracingASDynamicIndexingTestCase(void) = default;

    void checkSupport(Context &context) const override;
    void initPrograms(SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override;

private:
    const ResourceResidency m_residency;
};

class RayTracingASDynamicIndexingTestInstance : public TestInstance
{
public:
    RayTracingASDynamicIndexingTestInstance(Context &context, ResourceResidency accStructRes);
    ~RayTracingASDynamicIndexingTestInstance(void) = default;
    tcu::TestStatus iterate(void) override;

private:
    const ResourceResidency m_residency;
};

RayTracingASDynamicIndexingTestCase::RayTracingASDynamicIndexingTestCase(tcu::TestContext &context, const char *name,
                                                                         ResourceResidency accStructRes)
    : TestCase(context, name)
    , m_residency(accStructRes)
{
}

void RayTracingASDynamicIndexingTestCase::checkSupport(Context &context) const
{
    commonASTestsCheckSupport(context);
    context.requireDeviceFunctionality("VK_EXT_descriptor_indexing");

    // Check support for sparse binding resources
    if ((m_residency == ResourceResidency::SPARSE_BINDING) && (context.getDeviceFeatures().sparseBinding == VK_FALSE))
    {
        TCU_THROW(NotSupportedError, "sparseBinding feature is not supported");
    }
}

void RayTracingASDynamicIndexingTestCase::initPrograms(SourceCollections &programCollection) const
{
    const vk::SpirVAsmBuildOptions spvBuildOptions(programCollection.usedVulkanVersion, vk::SPIRV_VERSION_1_4, true);
    const vk::ShaderBuildOptions glslBuildOptions(programCollection.usedVulkanVersion, vk::SPIRV_VERSION_1_4, 0u, true);

    // raygen shader is defined in spir-v as it requires possing pointer to TLAS that was read from ssbo;
    // original spir-v code was generated using following glsl code but resulting spir-v code was modiifed
    //
    // #version 460 core
    // #extension GL_EXT_ray_tracing : require
    // #extension GL_EXT_nonuniform_qualifier : enable
    // #define ARRAY_SIZE 500
    // layout(location = 0) rayPayloadEXT uvec2 payload;    // offset and flag indicating if we are using descriptors or pointers

    // layout(set = 0, binding = 0) uniform accelerationStructureEXT tlasArray[ARRAY_SIZE];
    // layout(set = 0, binding = 1) readonly buffer topLevelASPointers {
    //     uvec2 ptr[];
    // } tlasPointers;
    // layout(set = 0, binding = 2) readonly buffer topLevelASIndices {
    //     uint idx[];
    // } tlasIndices;
    // layout(set = 0, binding = 3, std430) writeonly buffer Result {
    //     uint value[];
    // } result;

    // void main()
    // {
    //   float tmin            = 0.0;\n"
    //   float tmax            = 2.0;\n"
    //   vec3  origin          = vec3(0.25f, 0.5f, 1.0);\n"
    //   vec3  direction       = vec3(0.0,0.0,-1.0);\n"
    //   uint  activeTlasIndex = gl_LaunchIDEXT.x;\n"
    //   uint  activeTlasCount = gl_LaunchSizeEXT.x;\n"
    //   uint  tlasIndex       = tlasIndices.idx[nonuniformEXT(activeTlasIndex)];\n"

    //   atomicAdd(result.value[nonuniformEXT(activeTlasIndex)], 2);\n"
    //   payload = uvec2(activeTlasIndex + activeTlasCount.x, 0);\n"
    //   traceRayEXT(tlasArray[nonuniformEXT(tlasIndex)], gl_RayFlagsCullBackFacingTrianglesEXT, 0xFF, 0, 0, 0, origin, tmin, direction, tmax, 0);\n"

    //   atomicAdd(result.value[nonuniformEXT(activeTlasIndex + activeTlasCount * 2)], 5);\n"
    //   payload = uvec2(activeTlasIndex + activeTlasCount * 3, 1);\n"
    //   traceRayEXT(tlasArray[nonuniformEXT(tlasIndex)], gl_RayFlagsCullBackFacingTrianglesEXT, 0xFF, 0, 0, 0, origin, tmin, direction, tmax, 0);                // used to generate initial spirv
    //   //traceRayEXT(*tlasPointers.ptr[nonuniformEXT(tlasIndex)], gl_RayFlagsCullBackFacingTrianglesEXT, 0xFF, 0, 0, 0, origin, tmin, direction, tmax, 0);    // not available in glsl but should be done in spirv
    // };

    const std::string rgenSource =
        "OpCapability RayTracingKHR\n"
        "OpCapability ShaderNonUniform\n"
        "OpExtension \"SPV_EXT_descriptor_indexing\"\n"
        "OpExtension \"SPV_KHR_ray_tracing\"\n"
        "%1 = OpExtInstImport \"GLSL.std.450\"\n"
        "OpMemoryModel Logical GLSL450\n"
        "OpEntryPoint RayGenerationKHR %4 \"main\" %27 %33 %var_tlas_indices %var_result %60 %var_as_arr_ptr "
        "%var_as_pointers_ssbo\n"
        "OpDecorate %27 BuiltIn LaunchIdNV\n"
        "OpDecorate %33 BuiltIn LaunchSizeNV\n"
        "OpDecorate %37 ArrayStride 4\n"
        "OpMemberDecorate %38 0 NonWritable\n"
        "OpMemberDecorate %38 0 Offset 0\n"
        "OpDecorate %38 Block\n"
        "OpDecorate %var_tlas_indices DescriptorSet 0\n"
        "OpDecorate %var_tlas_indices Binding 2\n"
        "OpDecorate %44 NonUniform\n"
        "OpDecorate %46 NonUniform\n"
        "OpDecorate %47 NonUniform\n"
        "OpDecorate %48 ArrayStride 4\n"
        "OpMemberDecorate %49 0 NonReadable\n"
        "OpMemberDecorate %49 0 Offset 0\n"
        "OpDecorate %49 Block\n"
        "OpDecorate %var_result DescriptorSet 0\n"
        "OpDecorate %var_result Binding 3\n"
        "OpDecorate %53 NonUniform\n"
        "OpDecorate %60 Location 0\n"
        "OpDecorate %var_as_arr_ptr DescriptorSet 0\n"
        "OpDecorate %var_as_arr_ptr Binding 0\n"
        "OpDecorate %71 NonUniform\n"
        "OpDecorate %73 NonUniform\n"
        "OpDecorate %74 NonUniform\n"
        "OpDecorate %85 NonUniform\n"
        "OpDecorate %as_index NonUniform\n"
        "OpDecorate %as_device_addres NonUniform\n"
        "OpDecorate %104 ArrayStride 8\n"
        "OpMemberDecorate %105 0 NonWritable\n"
        "OpMemberDecorate %105 0 Offset 0\n"
        "OpDecorate %105 Block\n"
        "OpDecorate %var_as_pointers_ssbo DescriptorSet 0\n"
        "OpDecorate %var_as_pointers_ssbo Binding 1\n"
        // types, constants and variables
        "%2 = OpTypeVoid\n"
        "%3 = OpTypeFunction %2\n"
        "%6 = OpTypeFloat 32\n"
        "%7 = OpTypePointer Function %6\n"
        "%9 = OpConstant %6 0\n"
        "%11 = OpConstant %6 2\n"
        "%12 = OpTypeVector %6 3\n"
        "%13 = OpTypePointer Function %12\n"
        "%15 = OpConstant %6 0.25\n"
        "%16 = OpConstant %6 0.5\n"
        "%17 = OpConstant %6 1\n"
        "%18 = OpConstantComposite %12 %15 %16 %17\n"
        "%20 = OpConstant %6 -1\n"
        "%21 = OpConstantComposite %12 %9 %9 %20\n"
        "%type_uint32 = OpTypeInt 32 0\n"
        "%23 = OpTypePointer Function %type_uint32\n"
        "%25 = OpTypeVector %type_uint32 3\n"
        "%26 = OpTypePointer Input %25\n"
        "%27 = OpVariable %26 Input\n"
        "%28 = OpConstant %type_uint32 0\n"
        "%29 = OpTypePointer Input %type_uint32\n"
        "%33 = OpVariable %26 Input\n"
        "%37 = OpTypeRuntimeArray %type_uint32\n"
        "%38 = OpTypeStruct %37\n"
        "%39 = OpTypePointer StorageBuffer %38\n"
        "%var_tlas_indices = OpVariable %39 StorageBuffer\n"
        "%type_int32 = OpTypeInt 32 1\n"
        "%c_int32_0 = OpConstant %type_int32 0\n"
        "%45 = OpTypePointer StorageBuffer %type_uint32\n"
        "%48 = OpTypeRuntimeArray %type_uint32\n"
        "%49 = OpTypeStruct %48\n"
        "%50 = OpTypePointer StorageBuffer %49\n"
        "%var_result = OpVariable %50 StorageBuffer\n"
        "%55 = OpConstant %type_uint32 2\n"
        "%56 = OpConstant %type_uint32 1\n"
        "%58 = OpTypeVector %type_uint32 2\n"
        "%59 = OpTypePointer RayPayloadNV %58\n"
        "%60 = OpVariable %59 RayPayloadNV\n"
        "%type_as = OpTypeAccelerationStructureKHR\n"
        "%66 = OpConstant %type_uint32 500\n"
        "%67 = OpTypeArray %type_as %66\n"
        "%68 = OpTypePointer UniformConstant %67\n"
        "%var_as_arr_ptr = OpVariable %68 UniformConstant\n"
        "%72 = OpTypePointer UniformConstant %type_as\n"
        "%75 = OpConstant %type_uint32 16\n"
        "%76 = OpConstant %type_uint32 255\n"
        "%87 = OpConstant %type_uint32 5\n"
        "%91 = OpConstant %type_uint32 3\n"

        // <changed_section>
        "%104 = OpTypeRuntimeArray %58\n"
        "%105 = OpTypeStruct %104\n"
        "%106 = OpTypePointer StorageBuffer %105\n"
        "%var_as_pointers_ssbo = OpVariable %106 StorageBuffer\n"
        "%type_uint64_ssbo_ptr = OpTypePointer StorageBuffer %58\n"
        // </changed_section>

        // void main()
        "%4 = OpFunction %2 None %3\n"
        "%5 = OpLabel\n"
        "%8 = OpVariable %7 Function\n"
        "%10 = OpVariable %7 Function\n"
        "%14 = OpVariable %13 Function\n"
        "%19 = OpVariable %13 Function\n"
        "%24 = OpVariable %23 Function\n"
        "%32 = OpVariable %23 Function\n"
        "%36 = OpVariable %23 Function\n"
        "OpStore %8 %9\n"
        "OpStore %10 %11\n"
        "OpStore %14 %18\n"
        "OpStore %19 %21\n"
        "%30 = OpAccessChain %29 %27 %28\n"
        "%31 = OpLoad %type_uint32 %30\n"
        "OpStore %24 %31\n"
        "%34 = OpAccessChain %29 %33 %28\n"
        "%35 = OpLoad %type_uint32 %34\n"
        "OpStore %32 %35\n"
        "%43 = OpLoad %type_uint32 %24\n"
        "%44 = OpCopyObject %type_uint32 %43\n"
        "%46 = OpAccessChain %45 %var_tlas_indices %c_int32_0 %44\n"
        "%47 = OpLoad %type_uint32 %46\n"
        "OpStore %36 %47\n"
        // atomicAdd
        "%52 = OpLoad %type_uint32 %24\n"
        "%53 = OpCopyObject %type_uint32 %52\n"
        "%54 = OpAccessChain %45 %var_result %c_int32_0 %53\n"
        "%57 = OpAtomicIAdd %type_uint32 %54 %56 %28 %55\n"
        // setup payload
        "%61 = OpLoad %type_uint32 %24\n"
        "%62 = OpLoad %type_uint32 %32\n"
        "%63 = OpIAdd %type_uint32 %61 %62\n"
        "%64 = OpCompositeConstruct %58 %63 %28\n"
        "OpStore %60 %64\n"
        // trace rays using tlas from array
        "%70 = OpLoad %type_uint32 %36\n"
        "%71 = OpCopyObject %type_uint32 %70\n"
        "%73 = OpAccessChain %72 %var_as_arr_ptr %71\n"
        "%74 = OpLoad %type_as %73\n"
        "%77 = OpLoad %12 %14\n"
        "%78 = OpLoad %6 %8\n"
        "%79 = OpLoad %12 %19\n"
        "%80 = OpLoad %6 %10\n"
        "OpTraceRayKHR %74 %75 %76 %28 %28 %28 %77 %78 %79 %80 %60\n"
        // atomicAdd
        "%81 = OpLoad %type_uint32 %24\n"
        "%82 = OpLoad %type_uint32 %32\n"
        "%83 = OpIMul %type_uint32 %82 %55\n"
        "%84 = OpIAdd %type_uint32 %81 %83\n"
        "%85 = OpCopyObject %type_uint32 %84\n"
        "%86 = OpAccessChain %45 %var_result %c_int32_0 %85\n"
        "%88 = OpAtomicIAdd %type_uint32 %86 %56 %28 %87\n"
        // setup payload
        "%89 = OpLoad %type_uint32 %24\n"
        "%90 = OpLoad %type_uint32 %32\n"
        "%92 = OpIMul %type_uint32 %90 %91\n"
        "%93 = OpIAdd %type_uint32 %89 %92\n"
        "%94 = OpCompositeConstruct %58 %93 %56\n"
        "OpStore %60 %94\n"
        // trace rays using pointers to tlas
        "%95 = OpLoad %type_uint32 %36\n"
        "%as_index = OpCopyObject %type_uint32 %95\n"

        // <changed_section> OLD
        "%as_device_addres_ptr = OpAccessChain %type_uint64_ssbo_ptr %var_as_pointers_ssbo %c_int32_0 %as_index\n"
        "%as_device_addres = OpLoad %58 %as_device_addres_ptr\n"
        "%as_to_use = OpConvertUToAccelerationStructureKHR %type_as %as_device_addres\n"
        // </changed_section>

        "%99 = OpLoad %12 %14\n"
        "%100 = OpLoad %6 %8\n"
        "%101 = OpLoad %12 %19\n"
        "%102 = OpLoad %6 %10\n"
        "OpTraceRayKHR %as_to_use %75 %76 %28 %28 %28 %99 %100 %101 %102 %60\n"
        "OpReturn\n"
        "OpFunctionEnd\n";
    programCollection.spirvAsmSources.add("rgen") << rgenSource << spvBuildOptions;

    std::string chitSource = "#version 460 core\n"
                             "#extension GL_EXT_ray_tracing : require\n"
                             "#extension GL_EXT_nonuniform_qualifier : enable\n"
                             "layout(location = 0) rayPayloadInEXT uvec2 payload;\n"
                             "\n"
                             "layout(set = 0, binding = 3) writeonly buffer Result {\n"
                             "    uint value[];\n"
                             "} result;\n"
                             "void main()\n"
                             "{\n"
                             // payload.y is 0 or 1 so we will add 3 or 7 (just two prime numbers)
                             "    atomicAdd(result.value[nonuniformEXT(payload.x)], 3 + payload.y * 4);\n"
                             "}\n";
    programCollection.glslSources.add("chit") << glu::ClosestHitSource(chitSource) << glslBuildOptions;
}

TestInstance *RayTracingASDynamicIndexingTestCase::createInstance(Context &context) const
{
    return new RayTracingASDynamicIndexingTestInstance(context, m_residency);
}

RayTracingASDynamicIndexingTestInstance::RayTracingASDynamicIndexingTestInstance(Context &context,
                                                                                 ResourceResidency accStructRes)
    : vkt::TestInstance(context)
    , m_residency(accStructRes)
{
}

tcu::TestStatus RayTracingASDynamicIndexingTestInstance::iterate(void)
{
    const InstanceInterface &vki            = m_context.getInstanceInterface();
    const DeviceInterface &vkd              = m_context.getDeviceInterface();
    const VkDevice device                   = m_context.getDevice();
    const VkPhysicalDevice physicalDevice   = m_context.getPhysicalDevice();
    const uint32_t queueFamilyIndex         = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue                     = m_context.getUniversalQueue();
    Allocator &allocator                    = m_context.getDefaultAllocator();
    const uint32_t shaderGroupHandleSize    = getShaderGroupSize(vki, physicalDevice);
    const uint32_t shaderGroupBaseAlignment = getShaderGroupBaseAlignment(vki, physicalDevice);
    const uint32_t tlasCount                = 500; // changing this will require also changing shaders
    const uint32_t activeTlasCount          = 32;  // number of tlas out of <tlasCount> that will be active

    const Move<VkDescriptorSetLayout> descriptorSetLayout =
        DescriptorSetLayoutBuilder()
            .addArrayBinding(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, tlasCount, ALL_RAY_TRACING_STAGES)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                              ALL_RAY_TRACING_STAGES) // pointers to all acceleration structures
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                              ALL_RAY_TRACING_STAGES) // ssbo with indices of all acceleration structures
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, ALL_RAY_TRACING_STAGES) // ssbo with result values
            .build(vkd, device);

    const Move<VkDescriptorPool> descriptorPool =
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, tlasCount)
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
            .build(vkd, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
    const Move<VkDescriptorSet> descriptorSet = makeDescriptorSet(vkd, device, *descriptorPool, *descriptorSetLayout);

    de::MovePtr<RayTracingPipeline> rayTracingPipeline = de::newMovePtr<RayTracingPipeline>();
    rayTracingPipeline->addShader(VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                                  createShaderModule(vkd, device, m_context.getBinaryCollection().get("rgen"), 0), 0);
    rayTracingPipeline->addShader(VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
                                  createShaderModule(vkd, device, m_context.getBinaryCollection().get("chit"), 0), 1);

    const Move<VkPipelineLayout> pipelineLayout = makePipelineLayout(vkd, device, descriptorSetLayout.get());
    Move<VkPipeline> pipeline                   = rayTracingPipeline->createPipeline(vkd, device, *pipelineLayout);
    de::MovePtr<BufferWithMemory> raygenShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
        vkd, device, *pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 0, 1);
    de::MovePtr<BufferWithMemory> hitShaderBindingTable = rayTracingPipeline->createShaderBindingTable(
        vkd, device, *pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 1, 1);

    const VkStridedDeviceAddressRegionKHR raygenShaderBindingTableRegion =
        makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, raygenShaderBindingTable->get(), 0),
                                          shaderGroupHandleSize, shaderGroupHandleSize);
    const VkStridedDeviceAddressRegionKHR missShaderBindingTableRegion = makeStridedDeviceAddressRegionKHR(0, 0, 0);
    const VkStridedDeviceAddressRegionKHR hitShaderBindingTableRegion =
        makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, hitShaderBindingTable->get(), 0),
                                          shaderGroupHandleSize, shaderGroupHandleSize);
    const VkStridedDeviceAddressRegionKHR callableShaderBindingTableRegion = makeStridedDeviceAddressRegionKHR(0, 0, 0);

    const VkDeviceSize pointerBufferSize = tlasCount * sizeof(VkDeviceAddress);
    const VkBufferCreateInfo pointerBufferCreateInfo =
        makeBufferCreateInfo(pointerBufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    de::MovePtr<BufferWithMemory> pointerBuffer = de::MovePtr<BufferWithMemory>(
        new BufferWithMemory(vkd, device, allocator, pointerBufferCreateInfo,
                             MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress));

    const VkDeviceSize indicesBufferSize = activeTlasCount * sizeof(uint32_t);
    const VkBufferCreateInfo indicesBufferCreateInfo =
        makeBufferCreateInfo(indicesBufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    de::MovePtr<BufferWithMemory> indicesBuffer = de::MovePtr<BufferWithMemory>(
        new BufferWithMemory(vkd, device, allocator, indicesBufferCreateInfo, MemoryRequirement::HostVisible));

    const VkDeviceSize resultBufferSize = activeTlasCount * sizeof(uint32_t) * 4;
    const VkBufferCreateInfo resultBufferCreateInfo =
        makeBufferCreateInfo(resultBufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    de::MovePtr<BufferWithMemory> resultBuffer = de::MovePtr<BufferWithMemory>(
        new BufferWithMemory(vkd, device, allocator, resultBufferCreateInfo, MemoryRequirement::HostVisible));

    const Move<VkCommandPool> cmdPool = createCommandPool(vkd, device, 0, queueFamilyIndex);
    const Move<VkCommandBuffer> cmdBuffer =
        allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    de::SharedPtr<BottomLevelAccelerationStructure> blas =
        de::SharedPtr<BottomLevelAccelerationStructure>(makeBottomLevelAccelerationStructure().release());
    std::vector<de::MovePtr<TopLevelAccelerationStructure>> tlasVect(tlasCount);
    std::vector<VkDeviceAddress> tlasPtrVect(tlasCount);
    std::vector<VkAccelerationStructureKHR> tlasVkVect;

    AccelerationStructBufferProperties bufferProps;
    bufferProps.props.residency = m_residency;
    bufferProps.props.queue =
        m_residency != ResourceResidency::TRADITIONAL ? m_context.getSparseQueue() : VK_NULL_HANDLE;

    // randomly scatter active AS across the range
    deRandom rnd;
    deRandom_init(&rnd, 123);
    std::set<uint32_t> asIndicesSet;
    while (asIndicesSet.size() < activeTlasCount)
        asIndicesSet.insert(deRandom_getUint32(&rnd) % tlasCount);

    // fill indices buffer
    uint32_t helperIndex       = 0;
    auto &indicesBufferAlloc   = indicesBuffer->getAllocation();
    uint32_t *indicesBufferPtr = reinterpret_cast<uint32_t *>(indicesBufferAlloc.getHostPtr());
    std::for_each(asIndicesSet.begin(), asIndicesSet.end(),
                  [&helperIndex, indicesBufferPtr](const uint32_t &index) { indicesBufferPtr[helperIndex++] = index; });
    vk::flushAlloc(vkd, device, indicesBufferAlloc);

    // clear result buffer
    auto &resultBufferAlloc = resultBuffer->getAllocation();
    void *resultBufferPtr   = resultBufferAlloc.getHostPtr();
    std::memset(resultBufferPtr, 0, static_cast<size_t>(resultBufferSize));
    vk::flushAlloc(vkd, device, resultBufferAlloc);

    beginCommandBuffer(vkd, *cmdBuffer, 0u);
    {
        // build bottom level acceleration structure
        blas->setGeometryData(
            {
                {0.0, 0.0, 0.0},
                {1.0, 0.0, 0.0},
                {0.0, 1.0, 0.0},
            },
            true, VK_GEOMETRY_OPAQUE_BIT_KHR);

        blas->createAndBuild(vkd, device, *cmdBuffer, allocator, bufferProps);

        // build top level acceleration structures
        for (uint32_t tlasIndex = 0; tlasIndex < tlasCount; ++tlasIndex)
        {
            auto &tlas = tlasVect[tlasIndex];
            tlas       = makeTopLevelAccelerationStructure();
            tlas->setInstanceCount(1);
            tlas->addInstance(blas);
            if (!asIndicesSet.count(tlasIndex))
            {
                // tlas that are not in asIndicesSet should be empty but it is hard to do
                // that with current cts utils so we are marking them as inactive instead
                tlas->setInactiveInstances(true);
            }
            tlas->createAndBuild(vkd, device, *cmdBuffer, allocator, bufferProps);

            // get acceleration structure device address
            const VkAccelerationStructureDeviceAddressInfoKHR addressInfo = {
                VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, // VkStructureType                sType
                nullptr,        // const void*                    pNext
                *tlas->getPtr() // VkAccelerationStructureKHR    accelerationStructure
            };
            VkDeviceAddress vkda   = vkd.getAccelerationStructureDeviceAddressKHR(device, &addressInfo);
            tlasPtrVect[tlasIndex] = vkda;
        }

        // fill pointer buffer
        vkd.cmdUpdateBuffer(*cmdBuffer, **pointerBuffer, 0, pointerBufferSize, tlasPtrVect.data());

        // wait for data transfers
        const VkMemoryBarrier bufferUploadBarrier =
            makeMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, &bufferUploadBarrier, 1u);

        // wait for as build
        const VkMemoryBarrier asBuildBarrier = makeMemoryBarrier(VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                                                                 VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
        cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                                 VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, &asBuildBarrier, 1u);

        tlasVkVect.reserve(tlasCount);
        for (auto &tlas : tlasVect)
            tlasVkVect.push_back(*tlas->getPtr());

        VkWriteDescriptorSetAccelerationStructureKHR accelerationStructureWriteDescriptorSet = {
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, // VkStructureType sType;
            nullptr,                                                           // const void* pNext;
            tlasCount,                                                         // uint32_t accelerationStructureCount;
            tlasVkVect.data(), // const VkAccelerationStructureKHR* pAccelerationStructures;
        };

        const vk::VkDescriptorBufferInfo pointerBufferInfo =
            makeDescriptorBufferInfo(**pointerBuffer, 0u, VK_WHOLE_SIZE);
        const vk::VkDescriptorBufferInfo indicesBufferInfo =
            makeDescriptorBufferInfo(**indicesBuffer, 0u, VK_WHOLE_SIZE);
        const vk::VkDescriptorBufferInfo resultInfo = makeDescriptorBufferInfo(**resultBuffer, 0u, VK_WHOLE_SIZE);

        DescriptorSetUpdateBuilder()
            .writeArray(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                        VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, tlasCount,
                        &accelerationStructureWriteDescriptorSet)
            .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u),
                         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &pointerBufferInfo)
            .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(2u),
                         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &indicesBufferInfo)
            .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(3u),
                         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &resultInfo)
            .update(vkd, device);

        vkd.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipelineLayout, 0, 1,
                                  &descriptorSet.get(), 0, nullptr);

        vkd.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipeline);

        cmdTraceRays(vkd, *cmdBuffer, &raygenShaderBindingTableRegion, &missShaderBindingTableRegion,
                     &hitShaderBindingTableRegion, &callableShaderBindingTableRegion, activeTlasCount, 1, 1);

        const VkMemoryBarrier postTraceMemoryBarrier =
            makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, &postTraceMemoryBarrier);
    }
    endCommandBuffer(vkd, *cmdBuffer);

    submitCommandsAndWait(vkd, device, queue, cmdBuffer.get());

    invalidateMappedMemoryRange(vkd, device, resultBuffer->getAllocation().getMemory(),
                                resultBuffer->getAllocation().getOffset(), resultBufferSize);

    // verify result buffer
    uint32_t failures         = 0;
    const uint32_t *resultPtr = reinterpret_cast<uint32_t *>(resultBuffer->getAllocation().getHostPtr());
    for (uint32_t index = 0; index < activeTlasCount; ++index)
    {
        failures += (resultPtr[0 * activeTlasCount + index] != 2) + (resultPtr[1 * activeTlasCount + index] != 3) +
                    (resultPtr[2 * activeTlasCount + index] != 5) + (resultPtr[3 * activeTlasCount + index] != 7);
    }

    if (failures)
        return tcu::TestStatus::fail(de::toString(failures) + " failures, " +
                                     de::toString(4 * activeTlasCount - failures) + " are ok");
    return tcu::TestStatus::pass("Pass");
}

// Tests the vkGetDeviceAccelerationStructureKHR routine
class RayTracingDeviceASCompabilityKHRTestInstance : public TestInstance
{
public:
    RayTracingDeviceASCompabilityKHRTestInstance(Context &context, const de::SharedPtr<TestParams> params)
        : TestInstance(context)
        , m_params(params)
    {
    }

    tcu::TestStatus iterate(void) override;

protected:
    template <class ASType>
    bool performTest(VkCommandPool cmdPool, VkCommandBuffer cmdBuffer,
                     const std::vector<de::SharedPtr<ASType>> sourceStructures,
                     const std::vector<VkDeviceSize> &copySizes, const std::vector<VkDeviceSize> &compactSizes);

    VkAccelerationStructureCompatibilityKHR getDeviceASCompatibilityKHR(const uint8_t *versionInfoData);
    std::string getUUIDsString(const uint8_t *header) const;

private:
    const de::SharedPtr<TestParams> m_params;
};

// Tests for updating botto-level AS(s) address(es) in top-level AS's header
class RayTracingHeaderBottomAddressTestInstance : public TestInstance
{
public:
    RayTracingHeaderBottomAddressTestInstance(Context &context, const de::SharedPtr<TestParams> params)
        : TestInstance(context)
        , m_params(params)
    {
    }
    tcu::TestStatus iterate(void) override;

protected:
    de::SharedPtr<TopLevelAccelerationStructure> prepareTopAccelerationStructure(const DeviceInterface &vk,
                                                                                 VkDevice device, Allocator &allocator,
                                                                                 VkCommandBuffer cmdBuffer,
                                                                                 VkQueue queue);

    bool areAddressesTheSame(const std::vector<uint64_t> &addresses,
                             const SerialStorage::AccelerationStructureHeader *header);

    bool areAddressesDifferent(const std::vector<uint64_t> &addresses1, const std::vector<uint64_t> &addresses2);

private:
    const de::SharedPtr<TestParams> m_params;
};

class RayTracingDeviceASCompabilityKHRTestCase : public TestCase
{
public:
    RayTracingDeviceASCompabilityKHRTestCase(tcu::TestContext &ctx, const char *name,
                                             const de::SharedPtr<TestParams> params)
        : TestCase(ctx, name)
        , m_params(params)
    {
    }

    void checkSupport(Context &context) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new RayTracingDeviceASCompabilityKHRTestInstance(context, m_params);
    }

private:
    de::SharedPtr<TestParams> m_params;
};

class RayTracingHeaderBottomAddressTestCase : public TestCase
{
public:
    RayTracingHeaderBottomAddressTestCase(tcu::TestContext &ctx, const char *name,
                                          const de::SharedPtr<TestParams> params)
        : TestCase(ctx, name)
        , m_params(params)
    {
    }

    void checkSupport(Context &context) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new RayTracingHeaderBottomAddressTestInstance(context, m_params);
    }

private:
    de::SharedPtr<TestParams> m_params;
};

void RayTracingDeviceASCompabilityKHRTestCase ::checkSupport(Context &context) const
{
    context.requireInstanceFunctionality("VK_KHR_get_physical_device_properties2");
    context.requireDeviceFunctionality("VK_KHR_acceleration_structure");

    const VkPhysicalDeviceAccelerationStructureFeaturesKHR &accelerationStructureFeaturesKHR =
        context.getAccelerationStructureFeatures();
    if (m_params->buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR &&
        accelerationStructureFeaturesKHR.accelerationStructureHostCommands == false)
        TCU_THROW(NotSupportedError,
                  "Requires VkPhysicalDeviceAccelerationStructureFeaturesKHR.accelerationStructureHostCommands");

    // Check supported vertex format.
    checkAccelerationStructureVertexBufferFormat(context.getInstanceInterface(), context.getPhysicalDevice(),
                                                 m_params->vertexFormat);

    // Check support for sparse binding resources
    if ((m_params->resResidency == ResourceResidency::SPARSE_BINDING) &&
        (context.getDeviceFeatures().sparseBinding == VK_FALSE))
    {
        TCU_THROW(NotSupportedError, "sparseBinding feature is not supported");
    }
}

void RayTracingHeaderBottomAddressTestCase ::checkSupport(Context &context) const
{
    context.requireDeviceFunctionality("VK_KHR_acceleration_structure");

    const VkPhysicalDeviceAccelerationStructureFeaturesKHR &accelerationStructureFeaturesKHR =
        context.getAccelerationStructureFeatures();
    if (m_params->buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR &&
        accelerationStructureFeaturesKHR.accelerationStructureHostCommands == false)
        TCU_THROW(NotSupportedError,
                  "Requires VkPhysicalDeviceAccelerationStructureFeaturesKHR.accelerationStructureHostCommands");

    // Check supported vertex format.
    checkAccelerationStructureVertexBufferFormat(context.getInstanceInterface(), context.getPhysicalDevice(),
                                                 m_params->vertexFormat);
}

VkAccelerationStructureCompatibilityKHR RayTracingDeviceASCompabilityKHRTestInstance::getDeviceASCompatibilityKHR(
    const uint8_t *versionInfoData)
{
    const VkDevice device      = m_context.getDevice();
    const DeviceInterface &vkd = m_context.getDeviceInterface();

    VkAccelerationStructureCompatibilityKHR compability = VK_ACCELERATION_STRUCTURE_COMPATIBILITY_MAX_ENUM_KHR;

    const VkAccelerationStructureVersionInfoKHR versionInfo = {
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_VERSION_INFO_KHR, // sType
        nullptr,                                                   // pNext
        versionInfoData                                            // pVersionData
    };

    vkd.getDeviceAccelerationStructureCompatibilityKHR(device, &versionInfo, &compability);

    return compability;
}

std::string RayTracingDeviceASCompabilityKHRTestInstance::getUUIDsString(const uint8_t *header) const
{
    std::stringstream ss;

    int offset         = 0;
    const int widths[] = {4, 2, 2, 2, 6};

    for (int h = 0; h < 2; ++h)
    {
        if (h)
            ss << ' ';

        for (int w = 0; w < DE_LENGTH_OF_ARRAY(widths); ++w)
        {
            if (w)
                ss << '-';

            for (int i = 0; i < widths[w]; ++i)
                ss << std::hex << std::uppercase << static_cast<int>(header[i + offset]);

            offset += widths[w];
        }
    }

    return ss.str();
}

tcu::TestStatus RayTracingDeviceASCompabilityKHRTestInstance::iterate(void)
{
    const DeviceInterface &vkd      = m_context.getDeviceInterface();
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue             = m_context.getUniversalQueue();
    Allocator &allocator            = m_context.getDefaultAllocator();

    const Move<VkCommandPool> cmdPool =
        createCommandPool(vkd, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex);
    const Move<VkCommandBuffer> cmdBuffer =
        allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    bool result = false;

    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> bottomStructures;
    std::vector<VkAccelerationStructureKHR> bottomHandles;
    std::vector<de::SharedPtr<TopLevelAccelerationStructure>> topStructures;
    std::vector<VkAccelerationStructureKHR> topHandles;
    Move<VkQueryPool> queryPoolCompact;
    Move<VkQueryPool> queryPoolSerial;
    std::vector<VkDeviceSize> compactSizes;
    std::vector<VkDeviceSize> serialSizes;

    AccelerationStructBufferProperties bufferProps;
    bufferProps.props.residency = m_params->resResidency;
    bufferProps.props.queue =
        m_params->resResidency != ResourceResidency::TRADITIONAL ? m_context.getSparseQueue() : VK_NULL_HANDLE;

    beginCommandBuffer(vkd, *cmdBuffer, 0u);

    bottomStructures = m_params->testConfiguration->initBottomAccelerationStructures(m_context, *m_params);
    for (auto &blas : bottomStructures)
    {
        blas->setBuildType(m_params->buildType);
        blas->setBuildFlags(VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR);
        blas->createAndBuild(vkd, device, *cmdBuffer, allocator, bufferProps);
        bottomHandles.push_back(*(blas->getPtr()));
    }

    if (m_params->operationTarget == OT_TOP_ACCELERATION)
    {
        de::MovePtr<TopLevelAccelerationStructure> tlas =
            m_params->testConfiguration->initTopAccelerationStructure(m_context, *m_params, bottomStructures);
        tlas->setBuildType(m_params->buildType);
        tlas->setBuildFlags(VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR);
        tlas->createAndBuild(vkd, device, *cmdBuffer, allocator, bufferProps);
        topHandles.push_back(*(tlas->getPtr()));
        topStructures.push_back(de::SharedPtr<TopLevelAccelerationStructure>(tlas.release()));
    }

    const uint32_t queryCount = uint32_t(
        (m_params->operationTarget == OT_BOTTOM_ACCELERATION) ? bottomStructures.size() : topStructures.size());
    const std::vector<VkAccelerationStructureKHR> &handles =
        (m_params->operationTarget == OT_BOTTOM_ACCELERATION) ? bottomHandles : topHandles;

    // query compact size
    if (m_params->buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
        queryPoolCompact =
            makeQueryPool(vkd, device, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, queryCount);
    queryAccelerationStructureSize(vkd, device, *cmdBuffer, handles, m_params->buildType, *queryPoolCompact,
                                   VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, 0u, compactSizes);

    // query serialization size
    if (m_params->buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
        queryPoolSerial =
            makeQueryPool(vkd, device, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR, queryCount);
    queryAccelerationStructureSize(vkd, device, *cmdBuffer, handles, m_params->buildType, queryPoolSerial.get(),
                                   VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR, 0u, serialSizes);

    endCommandBuffer(vkd, *cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, cmdBuffer.get());

    if (m_params->buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
    {
        VK_CHECK(vkd.getQueryPoolResults(device, *queryPoolCompact, 0u, queryCount, queryCount * sizeof(VkDeviceSize),
                                         compactSizes.data(), sizeof(VkDeviceSize),
                                         VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
        VK_CHECK(vkd.getQueryPoolResults(device, *queryPoolSerial, 0u, queryCount, queryCount * sizeof(VkDeviceSize),
                                         serialSizes.data(), sizeof(VkDeviceSize),
                                         VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));

        vkd.resetCommandPool(device, *cmdPool, VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT);
    }

    if (m_params->operationTarget == OT_BOTTOM_ACCELERATION)
        result = performTest<BottomLevelAccelerationStructure>(*cmdPool, *cmdBuffer, bottomStructures, compactSizes,
                                                               serialSizes);
    else
        result =
            performTest<TopLevelAccelerationStructure>(*cmdPool, *cmdBuffer, topStructures, compactSizes, serialSizes);

    return result ? tcu::TestStatus::pass("") : tcu::TestStatus::fail("");
}

template <class ASType>
bool RayTracingDeviceASCompabilityKHRTestInstance::performTest(
    VkCommandPool cmdPool, VkCommandBuffer cmdBuffer, const std::vector<de::SharedPtr<ASType>> sourceStructures,
    const std::vector<VkDeviceSize> &compactSizes, const std::vector<VkDeviceSize> &serialSizes)
{
    const VkQueue queue        = m_context.getUniversalQueue();
    const VkDevice device      = m_context.getDevice();
    const DeviceInterface &vkd = m_context.getDeviceInterface();
    Allocator &allocator       = m_context.getDefaultAllocator();

    const uint32_t sourceStructuresCount = uint32_t(sourceStructures.size());

    Move<VkQueryPool> queryPoolCompactSerial;
    std::vector<VkDeviceSize> compactSerialSizes;

    std::vector<VkAccelerationStructureKHR> compactHandles;
    std::vector<de::SharedPtr<ASType>> compactStructures;

    std::vector<de::SharedPtr<SerialStorage>> sourceSerialized;
    std::vector<de::SharedPtr<SerialStorage>> compactSerialized;

    AccelerationStructBufferProperties bufferProps;
    bufferProps.props.residency = m_params->resResidency;
    bufferProps.props.queue =
        m_params->resResidency != ResourceResidency::TRADITIONAL ? m_context.getSparseQueue() : VK_NULL_HANDLE;

    // make compact copy of acceleration structure
    {
        beginCommandBuffer(vkd, cmdBuffer, 0u);

        for (size_t i = 0; i < sourceStructuresCount; ++i)
        {
            de::MovePtr<ASType> asCopy = makeAccelerationStructure<ASType>();
            asCopy->setBuildType(m_params->buildType);
            asCopy->createAndCopyFrom(vkd, device, cmdBuffer, allocator, bufferProps, sourceStructures[i].get(),
                                      compactSizes[i], 0u);
            compactHandles.push_back(*(asCopy->getPtr()));
            compactStructures.push_back(de::SharedPtr<ASType>(asCopy.release()));
        }

        // query serialization size of compact acceleration structures
        if (m_params->buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
            queryPoolCompactSerial = makeQueryPool(
                vkd, device, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR, sourceStructuresCount);
        queryAccelerationStructureSize(
            vkd, device, cmdBuffer, compactHandles, m_params->buildType, *queryPoolCompactSerial,
            VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR, 0u, compactSerialSizes);

        endCommandBuffer(vkd, cmdBuffer);
        submitCommandsAndWait(vkd, device, queue, cmdBuffer);

        if (m_params->buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
        {
            VK_CHECK(vkd.getQueryPoolResults(device, *queryPoolCompactSerial, 0u, sourceStructuresCount,
                                             (sourceStructuresCount * sizeof(VkDeviceSize)), compactSerialSizes.data(),
                                             sizeof(VkDeviceSize), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
            vkd.resetCommandPool(device, cmdPool, VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT);
        }
    }

    // serialize both structures to memory
    {
        beginCommandBuffer(vkd, cmdBuffer, 0u);

        for (size_t i = 0; i < sourceStructuresCount; ++i)
        {
            sourceSerialized.push_back(de::SharedPtr<SerialStorage>(
                new SerialStorage(vkd, device, allocator, m_params->buildType, serialSizes[i])));
            sourceStructures[i]->serialize(vkd, device, cmdBuffer, sourceSerialized.back().get());

            compactSerialized.push_back(de::SharedPtr<SerialStorage>(
                new SerialStorage(vkd, device, allocator, m_params->buildType, compactSerialSizes[i])));
            compactStructures[i]->serialize(vkd, device, cmdBuffer, compactSerialized.back().get());
        }

        endCommandBuffer(vkd, cmdBuffer);
        submitCommandsAndWait(vkd, device, queue, cmdBuffer);
    }

    // verify compatibility
    bool result = true;
    for (size_t i = 0; result && (i < sourceStructuresCount); ++i)
    {
        const uint8_t *s_header = static_cast<const uint8_t *>(sourceSerialized[i]->getHostAddressConst().hostAddress);
        const uint8_t *c_header = static_cast<const uint8_t *>(compactSerialized[i]->getHostAddressConst().hostAddress);

        const auto s_compability = getDeviceASCompatibilityKHR(s_header);
        const auto c_compability = getDeviceASCompatibilityKHR(c_header);

        result &= ((s_compability == c_compability) &&
                   (s_compability == VK_ACCELERATION_STRUCTURE_COMPATIBILITY_COMPATIBLE_KHR));

        if (!result)
        {
            tcu::TestLog &log = m_context.getTestContext().getLog();

            log << tcu::TestLog::Message << getUUIDsString(s_header) << " serialized AS compability failed"
                << tcu::TestLog::EndMessage;
            log << tcu::TestLog::Message << getUUIDsString(c_header) << " compact AS compability failed"
                << tcu::TestLog::EndMessage;
        }
    }

    return result;
}

de::SharedPtr<TopLevelAccelerationStructure> RayTracingHeaderBottomAddressTestInstance::prepareTopAccelerationStructure(
    const DeviceInterface &vk, VkDevice device, Allocator &allocator, VkCommandBuffer cmdBuffer, VkQueue queue)
{
    const std::vector<tcu::Vec3> geometryData = {
        {0.0, 0.0, 0.0},
        {1.0, 0.0, 0.0},
        {0.0, 1.0, 0.0},
    };

    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> bottoms;

    AccelerationStructBufferProperties bufferProps;
    bufferProps.props.residency = m_params->resResidency;
    bufferProps.props.queue     = queue;

    if (TopTestType::IDENTICAL_INSTANCES == m_params->topTestType)
    {
        auto blas = de::SharedPtr<BottomLevelAccelerationStructure>(makeBottomLevelAccelerationStructure().release());
        blas->setBuildType(m_params->buildType);
        blas->setGeometryData(geometryData, true, VK_GEOMETRY_OPAQUE_BIT_KHR);
        blas->createAndBuild(vk, device, cmdBuffer, allocator, bufferProps);
        for (uint32_t i = 0; i < m_params->width; ++i)
        {
            bottoms.emplace_back(blas);
        }
    }
    else if (TopTestType::DIFFERENT_INSTANCES == m_params->topTestType)
    {
        for (uint32_t i = 0; i < m_params->width; ++i)
        {
            auto blas =
                de::SharedPtr<BottomLevelAccelerationStructure>(makeBottomLevelAccelerationStructure().release());
            blas->setBuildType(m_params->buildType);
            blas->setGeometryData(geometryData, true, VK_GEOMETRY_OPAQUE_BIT_KHR);
            blas->createAndBuild(vk, device, cmdBuffer, allocator, bufferProps);
            bottoms.emplace_back(blas);
        }
    }
    else // TTT_MIX_INSTANCES == m_params->topTestType
    {
        for (uint32_t i = 0; i < m_params->width; ++i)
        {
            {
                auto blas1 =
                    de::SharedPtr<BottomLevelAccelerationStructure>(makeBottomLevelAccelerationStructure().release());
                blas1->setBuildType(m_params->buildType);
                blas1->setGeometryData(geometryData, true, VK_GEOMETRY_OPAQUE_BIT_KHR);
                blas1->createAndBuild(vk, device, cmdBuffer, allocator, bufferProps);
                bottoms.emplace_back(blas1);
            }

            {
                auto blas2 =
                    de::SharedPtr<BottomLevelAccelerationStructure>(makeBottomLevelAccelerationStructure().release());
                blas2->setBuildType(m_params->buildType);
                blas2->setGeometryData(geometryData, true, VK_GEOMETRY_OPAQUE_BIT_KHR);
                blas2->createAndBuild(vk, device, cmdBuffer, allocator, bufferProps);
                bottoms.emplace_back(blas2);
            }
        }
    }

    const std::size_t instanceCount = bottoms.size();

    de::MovePtr<TopLevelAccelerationStructure> tlas = makeTopLevelAccelerationStructure();
    tlas->setBuildType(m_params->buildType);
    tlas->setInstanceCount(instanceCount);

    for (std::size_t i = 0; i < instanceCount; ++i)
    {
        const VkTransformMatrixKHR transformMatrixKHR = {{
            //  float matrix[3][4];
            {1.0f, 0.0f, 0.0f, (float)i},
            {0.0f, 1.0f, 0.0f, (float)i},
            {0.0f, 0.0f, 1.0f, 0.0f},
        }};
        tlas->addInstance(bottoms[i], transformMatrixKHR, 0, m_params->cullMask, 0u,
                          getCullFlags((m_params->cullFlags)));
    }

    tlas->createAndBuild(vk, device, cmdBuffer, allocator, bufferProps);

    return de::SharedPtr<TopLevelAccelerationStructure>(tlas.release());
}

tcu::TestStatus RayTracingHeaderBottomAddressTestInstance::iterate(void)
{
    const DeviceInterface &vkd = m_context.getDeviceInterface();
    const VkDevice device      = m_context.getDevice();
    const uint32_t familyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue        = m_context.getUniversalQueue();
    const VkQueue sparseQueue =
        m_params->resResidency != ResourceResidency::TRADITIONAL ? m_context.getSparseQueue() : VK_NULL_HANDLE;
    Allocator &allocator = m_context.getDefaultAllocator();

    const Move<VkCommandPool> cmdPool =
        createCommandPool(vkd, device, vk::VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, familyIndex);
    const Move<VkCommandBuffer> cmdBuffer =
        allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vkd, *cmdBuffer, 0);
    de::SharedPtr<TopLevelAccelerationStructure> src =
        prepareTopAccelerationStructure(vkd, device, allocator, *cmdBuffer, sparseQueue);
    endCommandBuffer(vkd, *cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, *cmdBuffer);

    de::MovePtr<TopLevelAccelerationStructure> dst = makeTopLevelAccelerationStructure();

    const std::vector<uint64_t> inAddrs     = src->getSerializingAddresses(vkd, device);
    const std::vector<VkDeviceSize> inSizes = src->getSerializingSizes(vkd, device, queue, familyIndex);

    const SerialInfo serialInfo(inAddrs, inSizes);
    SerialStorage deepStorage(vkd, device, allocator, m_params->buildType, serialInfo);

    AccelerationStructBufferProperties bufferProps;
    bufferProps.props.residency = m_params->resResidency;
    bufferProps.props.queue     = sparseQueue;

    // make deep serialization - top-level AS width bottom-level structures that it owns
    vkd.resetCommandBuffer(*cmdBuffer, 0);
    beginCommandBuffer(vkd, *cmdBuffer, 0);
    src->serialize(vkd, device, *cmdBuffer, &deepStorage);
    endCommandBuffer(vkd, *cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, *cmdBuffer);

    // deserialize all from the previous step to a new top-level AS
    // bottom-level structure addresses should be updated when deep data is deserialized
    vkd.resetCommandBuffer(*cmdBuffer, 0);
    beginCommandBuffer(vkd, *cmdBuffer, 0);
    dst->createAndDeserializeFrom(vkd, device, *cmdBuffer, allocator, bufferProps, &deepStorage);
    endCommandBuffer(vkd, *cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, *cmdBuffer);

    SerialStorage shallowStorage(vkd, device, allocator, m_params->buildType, inSizes[0]);

    // make shallow serialization - only top-level AS without bottom-level structures
    vkd.resetCommandBuffer(*cmdBuffer, 0);
    beginCommandBuffer(vkd, *cmdBuffer, 0);
    dst->serialize(vkd, device, *cmdBuffer, &shallowStorage);
    endCommandBuffer(vkd, *cmdBuffer);
    submitCommandsAndWait(vkd, device, queue, *cmdBuffer);

    // get data to verification
    const std::vector<uint64_t> outAddrs                     = dst->getSerializingAddresses(vkd, device);
    const SerialStorage::AccelerationStructureHeader *header = shallowStorage.getASHeader();

    return (areAddressesDifferent(inAddrs, outAddrs) && areAddressesTheSame(outAddrs, header)) ?
               tcu::TestStatus::pass("") :
               tcu::TestStatus::fail("");
}

bool RayTracingHeaderBottomAddressTestInstance::areAddressesTheSame(
    const std::vector<uint64_t> &addresses, const SerialStorage::AccelerationStructureHeader *header)
{
    const uint32_t cbottoms = uint32_t(addresses.size() - 1);

    // header should contain the same number of handles as serialized/deserialized top-level AS
    if (cbottoms != header->handleCount)
        return false;

    std::set<uint64_t> refAddrs;
    std::set<uint64_t> checkAddrs;

    // distinct, squach and sort address list
    for (uint32_t i = 0; i < cbottoms; ++i)
    {
        refAddrs.insert(addresses[i + 1]);
        checkAddrs.insert(header->handleArray[i]);
    }

    return std::equal(refAddrs.begin(), refAddrs.end(), checkAddrs.begin());
}

bool RayTracingHeaderBottomAddressTestInstance::areAddressesDifferent(const std::vector<uint64_t> &addresses1,
                                                                      const std::vector<uint64_t> &addresses2)
{
    // the number of addresses must be equal
    if (addresses1.size() != addresses2.size())
        return false;

    // adresses of top-level AS must differ
    if (addresses1[0] == addresses2[0])
        return false;

    std::set<uint64_t> addrs1;
    std::set<uint64_t> addrs2;
    uint32_t matches        = 0;
    const uint32_t cbottoms = uint32_t(addresses1.size() - 1);

    for (uint32_t i = 0; i < cbottoms; ++i)
    {
        addrs1.insert(addresses1[i + 1]);
        addrs2.insert(addresses2[i + 1]);
    }

    // the first addresses set must not contain any address from the second addresses set
    for (auto &addr1 : addrs1)
    {
        if (addrs2.end() != addrs2.find(addr1))
            ++matches;
    }

    return (matches == 0);
}

template <class X, class... Y>
inline de::SharedPtr<X> makeShared(Y &&...ctorArgs)
{
    return de::SharedPtr<X>(new X(std::forward<Y>(ctorArgs)...));
}
template <class X, class... Y>
inline de::MovePtr<X> makeMovePtr(Y &&...ctorArgs)
{
    return de::MovePtr<X>(new X(std::forward<Y>(ctorArgs)...));
}
template <class X>
inline de::SharedPtr<X> makeSharedFrom(const X &x)
{
    return makeShared<X>(x);
}

struct QueryPoolResultsParams
{
    enum class Type
    {
        StructureSize,
        PointerCount
    } queryType;
    VkAccelerationStructureBuildTypeKHR buildType;
    uint32_t blasCount;
    bool inVkBuffer;
    bool compacted;
    ResourceResidency accStructRes;
    bool queryAvailablityBit;
};

typedef de::SharedPtr<const QueryPoolResultsParams> QueryPoolResultsParamsPtr;

struct ASInterface;
typedef de::SharedPtr<ASInterface> ASInterfacePtr;

class QueryPoolResultsInstance : public TestInstance
{
public:
    using TlasPtr = de::SharedPtr<TopLevelAccelerationStructure>;
    using BlasPtr = de::SharedPtr<BottomLevelAccelerationStructure>;

    QueryPoolResultsInstance(Context &context, QueryPoolResultsParamsPtr params)
        : TestInstance(context)
        , m_params(params)
    {
    }
    auto prepareBottomAccStructures(const DeviceInterface &vk, VkDevice device, Allocator &allocator,
                                    VkCommandBuffer cmdBuffer, VkQueue queue) -> std::vector<BlasPtr>;
    TlasPtr prepareTopAccStructure(const DeviceInterface &vk, VkDevice device, Allocator &allocator,
                                   VkCommandBuffer cmdBuffer, VkQueue queue, const std::vector<BlasPtr> &bottoms);

protected:
    const QueryPoolResultsParamsPtr m_params;
};

struct ASInterface
{
    virtual ~ASInterface()
    {
    }
    virtual VkAccelerationStructureKHR getPtr() const                               = 0;
    virtual VkAccelerationStructureBuildSizesInfoKHR getStructureBuildSizes() const = 0;
    virtual ASInterfacePtr clone(Context &ctx, VkAccelerationStructureBuildTypeKHR buildType, const VkCommandBuffer cmd,
                                 VkDeviceSize size, ResourceResidency res)          = 0;
};

template <class>
struct ASAllocator;
template <>
struct ASAllocator<QueryPoolResultsInstance::TlasPtr>
{
    typedef QueryPoolResultsInstance::TlasPtr TlasPtr;
    static TlasPtr alloc()
    {
        return TlasPtr(makeTopLevelAccelerationStructure().release());
    }
};
template <>
struct ASAllocator<QueryPoolResultsInstance::BlasPtr>
{
    typedef QueryPoolResultsInstance::BlasPtr BlasPtr;
    static BlasPtr alloc()
    {
        return BlasPtr(makeBottomLevelAccelerationStructure().release());
    }
};

template <class SharedPtrType>
struct ASInterfaceImpl : ASInterface
{
    SharedPtrType m_source;
    ASInterfaceImpl(SharedPtrType src) : m_source(src)
    {
    }
    virtual VkAccelerationStructureKHR getPtr() const override
    {
        return *m_source->getPtr();
    }
    virtual VkAccelerationStructureBuildSizesInfoKHR getStructureBuildSizes() const override
    {
        return m_source->getStructureBuildSizes();
    }
    virtual ASInterfacePtr clone(Context &ctx, VkAccelerationStructureBuildTypeKHR buildType, const VkCommandBuffer cmd,
                                 VkDeviceSize size, ResourceResidency res) override
    {
        const DeviceInterface &vk = ctx.getDeviceInterface();
        const VkDevice device     = ctx.getDevice();
        Allocator &allocator      = ctx.getDefaultAllocator();

        AccelerationStructBufferProperties bufferProps;
        bufferProps.props.residency = res;
        bufferProps.props.queue     = res != ResourceResidency::TRADITIONAL ? ctx.getSparseQueue() : VK_NULL_HANDLE;

        auto ptr = ASAllocator<SharedPtrType>::alloc();
        ptr->setBuildType(buildType);
        ptr->setBuildFlags(m_source->getBuildFlags());
        ptr->create(vk, device, allocator, bufferProps, size);
        ptr->copyFrom(vk, device, cmd, m_source.get(), false);
        return de::SharedPtr<ASInterface>(new ASInterfaceImpl(ptr));
    }
};

template <class SharedPtrType>
ASInterfacePtr makeASInterfacePtr(SharedPtrType asPtr)
{
    return ASInterfacePtr(new ASInterfaceImpl<SharedPtrType>(asPtr));
}

class QueryPoolResultsSizeInstance : public QueryPoolResultsInstance
{
public:
    QueryPoolResultsSizeInstance(Context &context, QueryPoolResultsParamsPtr params)
        : QueryPoolResultsInstance(context, params)
    {
    }
    TestStatus iterate(void) override;
    std::vector<ASInterfacePtr> makeCopyOfStructures(const std::vector<ASInterfacePtr> &structs,
                                                     const std::vector<VkDeviceSize> sizes);
    std::vector<VkDeviceSize> getStructureSizes(const std::vector<VkAccelerationStructureKHR> &handles,
                                                bool &allBitsAvailable);
};

class QueryPoolResultsPointersInstance : public QueryPoolResultsInstance
{
public:
    QueryPoolResultsPointersInstance(Context &context, QueryPoolResultsParamsPtr params)
        : QueryPoolResultsInstance(context, params)
    {
    }

    TestStatus iterate(void) override;
};

class QueryPoolResultsCase : public TestCase
{
public:
    QueryPoolResultsCase(TestContext &ctx, const char *name, QueryPoolResultsParamsPtr params)
        : TestCase(ctx, name)
        , m_params(params)
    {
    }
    void checkSupport(Context &context) const override;
    TestInstance *createInstance(Context &context) const override;

    template <class T, class P = T (*)[1], class R = decltype(std::begin(*std::declval<P>()))>
    static auto makeStdBeginEnd(void *p, uint32_t n) -> std::pair<R, R>
    {
        auto tmp   = std::begin(*P(p));
        auto begin = tmp;
        std::advance(tmp, n);
        return {begin, tmp};
    }

private:
    const QueryPoolResultsParamsPtr m_params;
};

TestInstance *QueryPoolResultsCase::createInstance(Context &context) const
{
    switch (m_params->queryType)
    {
    case QueryPoolResultsParams::Type::StructureSize:
        return new QueryPoolResultsSizeInstance(context, m_params);
    case QueryPoolResultsParams::Type::PointerCount:
        return new QueryPoolResultsPointersInstance(context, m_params);
    }
    TCU_THROW(InternalError, "Unknown test type");
    return nullptr;
}

void QueryPoolResultsCase::checkSupport(Context &context) const
{
    context.requireDeviceFunctionality(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
    context.requireDeviceFunctionality(VK_KHR_RAY_TRACING_MAINTENANCE_1_EXTENSION_NAME);

    const VkPhysicalDeviceAccelerationStructureFeaturesKHR &accelerationStructureFeaturesKHR =
        context.getAccelerationStructureFeatures();
    if (m_params->buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR &&
        accelerationStructureFeaturesKHR.accelerationStructureHostCommands == false)
        TCU_THROW(NotSupportedError,
                  "Requires VkPhysicalDeviceAccelerationStructureFeaturesKHR.accelerationStructureHostCommands");

    const VkPhysicalDeviceRayTracingMaintenance1FeaturesKHR &maintenance1FeaturesKHR =
        context.getRayTracingMaintenance1Features();
    if (maintenance1FeaturesKHR.rayTracingMaintenance1 == VK_FALSE)
        TCU_THROW(NotSupportedError,
                  "Requires VkPhysicalDeviceRayTracingMaintenance1FeaturesKHR::rayTracingMaintenance1");

    // Check support for sparse binding resources
    if ((m_params->accStructRes == ResourceResidency::SPARSE_BINDING) &&
        (context.getDeviceFeatures().sparseBinding == VK_FALSE))
    {
        TCU_THROW(NotSupportedError, "sparseBinding feature is not supported");
    }
}

auto QueryPoolResultsInstance::prepareBottomAccStructures(const DeviceInterface &vk, VkDevice device,
                                                          Allocator &allocator, VkCommandBuffer cmdBuffer,
                                                          VkQueue queue) -> std::vector<BlasPtr>
{
    std::vector<Vec3> triangle = {
        {0.0, 0.0, 0.0},
        {0.5, 0.0, 0.0},
        {0.0, 0.5, 0.0},
    };

    const uint32_t triangleCount = ((1 + m_params->blasCount) * m_params->blasCount) / 2;
    const float angle            = (4.0f * std::acos(0.0f)) / float(triangleCount);
    auto rotateCcwZ              = [&](const Vec3 &p, const Vec3 &center) -> tcu::Vec3
    {
        const float s = std::sin(angle);
        const float c = std::cos(angle);
        const auto t  = p - center;
        return tcu::Vec3(c * t.x() - s * t.y(), s * t.x() + c * t.y(), t.z()) + center;
    };
    auto nextGeometry = [&]() -> void
    {
        for (auto &vertex : triangle)
            vertex = rotateCcwZ(vertex, Vec3(0.0f, 0.0f, 0.0f));
    };

    std::vector<BlasPtr> bottoms(m_params->blasCount);

    AccelerationStructBufferProperties bufferProps;
    bufferProps.props.residency = m_params->accStructRes;
    bufferProps.props.queue     = queue;

    for (uint32_t b = 0; b < m_params->blasCount; ++b)
    {
        BlasPtr blas(makeBottomLevelAccelerationStructure().release());

        blas->setBuildType(m_params->buildType);
        if (m_params->compacted)
        {
            blas->setBuildFlags(VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR);
        }
        blas->addGeometry(triangle, true, VK_GEOMETRY_OPAQUE_BIT_KHR);
        for (uint32_t geom = b; geom < m_params->blasCount; ++geom)
        {
            nextGeometry();
            blas->addGeometry(triangle, true, VK_GEOMETRY_OPAQUE_BIT_KHR);
        }

        blas->createAndBuild(vk, device, cmdBuffer, allocator, bufferProps);

        bottoms[b] = blas;
    }

    return bottoms;
}

auto QueryPoolResultsInstance::prepareTopAccStructure(const DeviceInterface &vk, VkDevice device, Allocator &allocator,
                                                      VkCommandBuffer cmdBuffer, VkQueue queue,
                                                      const std::vector<BlasPtr> &bottoms) -> TlasPtr
{
    const std::size_t instanceCount = bottoms.size();

    AccelerationStructBufferProperties bufferProps;
    bufferProps.props.residency = m_params->accStructRes;
    bufferProps.props.queue     = queue;

    de::MovePtr<TopLevelAccelerationStructure> tlas = makeTopLevelAccelerationStructure();
    tlas->setBuildType(m_params->buildType);
    if (m_params->compacted)
    {
        tlas->setBuildFlags(VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR);
    }
    tlas->setInstanceCount(instanceCount);

    for (std::size_t i = 0; i < instanceCount; ++i)
    {
        tlas->addInstance(bottoms[i], identityMatrix3x4, 0, 0xFFu, 0u, VkGeometryInstanceFlagsKHR(0));
    }

    tlas->createAndBuild(vk, device, cmdBuffer, allocator, bufferProps);

    return TlasPtr(tlas.release());
}

std::vector<VkDeviceSize> QueryPoolResultsSizeInstance::getStructureSizes(
    const std::vector<VkAccelerationStructureKHR> &handles, bool &allBitsAvailable)
{
    const DeviceInterface &vk  = m_context.getDeviceInterface();
    const VkDevice device      = m_context.getDevice();
    const uint32_t familyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue        = m_context.getUniversalQueue();
    Allocator &allocator       = m_context.getDefaultAllocator();

    const Move<VkCommandPool> cmdPool = createCommandPool(vk, device, 0, familyIndex);
    const Move<VkCommandBuffer> cmdBuffer =
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    const uint32_t queryCount = static_cast<uint32_t>(handles.size());

    Move<VkQueryPool> queryPoolSize =
        makeQueryPool(vk, device, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SIZE_KHR, queryCount);
    Move<VkQueryPool> queryPoolSerial =
        makeQueryPool(vk, device, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR, queryCount);
    Move<VkQueryPool> queryPoolCompact =
        m_params->compacted ?
            makeQueryPool(vk, device, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, queryCount) :
            Move<VkQueryPool>();

    de::MovePtr<BufferWithMemory> buffer;
    std::vector<VkDeviceSize> sizeSizes(queryCount, 0);
    std::vector<VkDeviceSize> serialSizes(queryCount, 0);
    std::vector<VkDeviceSize> compactSizes(queryCount, 0);

    if (m_params->inVkBuffer)
    {
        const auto vci = makeBufferCreateInfo((m_params->compacted ? 3 : 2) * queryCount * sizeof(VkDeviceSize),
                                              VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        buffer         = makeMovePtr<BufferWithMemory>(vk, device, allocator, vci,
                                               MemoryRequirement::Coherent | MemoryRequirement::HostVisible);
    }

    if (m_params->buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
    {
        beginCommandBuffer(vk, *cmdBuffer, 0);

        vk.cmdResetQueryPool(*cmdBuffer, *queryPoolSize, 0, queryCount);
        vk.cmdResetQueryPool(*cmdBuffer, *queryPoolSerial, 0, queryCount);
        if (m_params->compacted)
        {
            vk.cmdResetQueryPool(*cmdBuffer, *queryPoolCompact, 0, queryCount);
        }

        vk.cmdWriteAccelerationStructuresPropertiesKHR(
            *cmdBuffer, queryCount, handles.data(), VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SIZE_KHR, *queryPoolSize, 0);
        vk.cmdWriteAccelerationStructuresPropertiesKHR(*cmdBuffer, queryCount, handles.data(),
                                                       VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR,
                                                       *queryPoolSerial, 0);

        if (m_params->compacted)
        {
            vk.cmdWriteAccelerationStructuresPropertiesKHR(*cmdBuffer, queryCount, handles.data(),
                                                           VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
                                                           *queryPoolCompact, 0);
        }

        if (m_params->inVkBuffer)
        {
            vk.cmdCopyQueryPoolResults(*cmdBuffer, *queryPoolSize, 0, queryCount, **buffer,
                                       (0 * queryCount * sizeof(VkDeviceSize)), sizeof(VkDeviceSize),
                                       VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
            vk.cmdCopyQueryPoolResults(*cmdBuffer, *queryPoolSerial, 0, queryCount, **buffer,
                                       (1 * queryCount * sizeof(VkDeviceSize)), sizeof(VkDeviceSize),
                                       VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
            if (m_params->compacted)
            {
                vk.cmdCopyQueryPoolResults(*cmdBuffer, *queryPoolCompact, 0, queryCount, **buffer,
                                           (2 * queryCount * sizeof(VkDeviceSize)), sizeof(VkDeviceSize),
                                           VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
            }
        }
        endCommandBuffer(vk, *cmdBuffer);
        submitCommandsAndWait(vk, device, queue, *cmdBuffer);

        if (m_params->inVkBuffer)
        {
            Allocation &alloc = buffer->getAllocation();
            invalidateMappedMemoryRange(vk, device, alloc.getMemory(), alloc.getOffset(), VK_WHOLE_SIZE);

            uint8_t *ptrSize   = reinterpret_cast<uint8_t *>(alloc.getHostPtr());
            uint8_t *ptrSerial = ptrSize + queryCount * sizeof(VkDeviceSize);

            auto rangeSize   = QueryPoolResultsCase::makeStdBeginEnd<VkDeviceSize>(ptrSize, queryCount);
            auto rangeSerial = QueryPoolResultsCase::makeStdBeginEnd<VkDeviceSize>(ptrSerial, queryCount);

            std::copy_n(rangeSize.first, queryCount, sizeSizes.begin());
            std::copy_n(rangeSerial.first, queryCount, serialSizes.begin());

            if (m_params->compacted)
            {
                auto ptrCompact   = ptrSize + 2 * queryCount * sizeof(VkDeviceSize);
                auto rangeCompact = QueryPoolResultsCase::makeStdBeginEnd<VkDeviceSize>(ptrCompact, queryCount);
                std::copy_n(rangeCompact.first, queryCount, compactSizes.begin());
            }
        }
        else
        {
            if (!m_params->queryAvailablityBit)
            {
                VK_CHECK(vk.getQueryPoolResults(
                    device, *queryPoolSize, 0u, queryCount, queryCount * sizeof(VkDeviceSize), sizeSizes.data(),
                    sizeof(VkDeviceSize), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
                VK_CHECK(vk.getQueryPoolResults(
                    device, *queryPoolSerial, 0u, queryCount, queryCount * sizeof(VkDeviceSize), serialSizes.data(),
                    sizeof(VkDeviceSize), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
                if (m_params->compacted)
                {
                    VK_CHECK(vk.getQueryPoolResults(
                        device, *queryPoolCompact, 0u, queryCount, queryCount * sizeof(VkDeviceSize),
                        compactSizes.data(), sizeof(VkDeviceSize), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
                }
            }
            else
            {
                const uint32_t countWithAvailability = queryCount * 2u;
                std::vector<VkDeviceSize> sizeSizesWithAvailability(countWithAvailability, 0);
                std::vector<VkDeviceSize> serialSizesWithAvailability(countWithAvailability, 0);
                std::vector<VkDeviceSize> compactSizesWithAvailability(countWithAvailability, 0);

                size_t dataSize = countWithAvailability * sizeof(VkDeviceSize);
                VkQueryResultFlags queryFlags =
                    VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT;
                VkDeviceSize stride = sizeof(VkDeviceSize) * 2u;

                VkResult res;
                do
                {
                    res = vk.getQueryPoolResults(device, *queryPoolSize, 0u, queryCount, dataSize,
                                                 sizeSizesWithAvailability.data(), stride, queryFlags);
                } while (res != VK_SUCCESS);
                do
                {
                    res = vk.getQueryPoolResults(device, *queryPoolSerial, 0u, queryCount, dataSize,
                                                 serialSizesWithAvailability.data(), stride, queryFlags);
                } while (res != VK_SUCCESS);
                if (m_params->compacted)
                {
                    do
                    {
                        res = vk.getQueryPoolResults(device, *queryPoolCompact, 0u, queryCount, dataSize,
                                                     compactSizesWithAvailability.data(), stride, queryFlags);
                    } while (res != VK_SUCCESS);
                }

                allBitsAvailable = true;
                for (uint32_t i = 0; i < queryCount; ++i)
                {
                    sizeSizes[i]    = sizeSizesWithAvailability[i * 2];
                    serialSizes[i]  = serialSizesWithAvailability[i * 2];
                    compactSizes[i] = compactSizesWithAvailability[i * 2];

                    tcu::TestLog &log = m_context.getTestContext().getLog();
                    if (sizeSizesWithAvailability[i * 2 + 1] == 0)
                    {
                        allBitsAvailable = false;
                        log << tcu::TestLog::Message
                            << "vkGetQueryPoolResults() returned VK_SUCCESS but availability for query " << i
                            << " from query pool queryPoolSize is 0" << tcu::TestLog::EndMessage;
                    }
                    if (serialSizesWithAvailability[i * 2 + 1] == 0)
                    {
                        allBitsAvailable = false;
                        log << tcu::TestLog::Message
                            << "vkGetQueryPoolResults() returned VK_SUCCESS but availability for query " << i
                            << " from query pool queryPoolSerial is 0" << tcu::TestLog::EndMessage;
                    }
                    if (m_params->compacted && compactSizesWithAvailability[i * 2 + 1] == 0)
                    {
                        allBitsAvailable = false;
                        log << tcu::TestLog::Message
                            << "vkGetQueryPoolResults() returned VK_SUCCESS but availability for query " << i
                            << " from query pool queryPoolCompact is 0" << tcu::TestLog::EndMessage;
                    }
                }
            }
        }
    }
    else
    {
        vk.writeAccelerationStructuresPropertiesKHR(
            device, queryCount, handles.data(), VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SIZE_KHR,
            queryCount * sizeof(VkDeviceSize), sizeSizes.data(), sizeof(VkDeviceSize));
        vk.writeAccelerationStructuresPropertiesKHR(
            device, queryCount, handles.data(), VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR,
            queryCount * sizeof(VkDeviceSize), serialSizes.data(), sizeof(VkDeviceSize));
        if (m_params->compacted)
        {
            vk.writeAccelerationStructuresPropertiesKHR(
                device, queryCount, handles.data(), VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
                queryCount * sizeof(VkDeviceSize), compactSizes.data(), sizeof(VkDeviceSize));
        }
    }

    sizeSizes.insert(sizeSizes.end(), serialSizes.begin(), serialSizes.end());
    sizeSizes.insert(sizeSizes.end(), compactSizes.begin(), compactSizes.end());

    return sizeSizes;
}

std::vector<ASInterfacePtr> QueryPoolResultsSizeInstance::makeCopyOfStructures(
    const std::vector<ASInterfacePtr> &structs, const std::vector<VkDeviceSize> sizes)
{
    const DeviceInterface &vk = m_context.getDeviceInterface();
    const VkDevice device     = m_context.getDevice();
    const VkQueue queue       = m_context.getUniversalQueue();

    Move<VkCommandPool> cmdPool;
    Move<VkCommandBuffer> cmdBuffer;

    std::vector<ASInterfacePtr> copies;

    if (m_params->buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
    {
        const uint32_t familyIndex = m_context.getUniversalQueueFamilyIndex();
        cmdPool                    = createCommandPool(vk, device, 0, familyIndex);
        cmdBuffer                  = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
        beginCommandBuffer(vk, *cmdBuffer, 0u);
    }

    for (auto begin = structs.begin(), i = begin; i != structs.end(); ++i)
    {
        copies.push_back((*i)->clone(m_context, m_params->buildType, *cmdBuffer, sizes.at(std::distance(begin, i)),
                                     m_params->accStructRes));
    }

    if (m_params->buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
    {
        endCommandBuffer(vk, *cmdBuffer);
        submitCommandsAndWait(vk, device, queue, *cmdBuffer);
    }

    return copies;
}

TestStatus QueryPoolResultsSizeInstance::iterate(void)
{
    const DeviceInterface &vk  = m_context.getDeviceInterface();
    const VkDevice device      = m_context.getDevice();
    const uint32_t familyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue        = m_context.getUniversalQueue();
    const VkQueue sparseQueue =
        m_params->accStructRes != ResourceResidency::TRADITIONAL ? m_context.getSparseQueue() : VK_NULL_HANDLE;
    Allocator &allocator = m_context.getDefaultAllocator();

    const Move<VkCommandPool> cmdPool =
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, familyIndex);
    const Move<VkCommandBuffer> cmdBuffer =
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vk, *cmdBuffer, 0);
    const std::vector<BlasPtr> bottoms = prepareBottomAccStructures(vk, device, allocator, *cmdBuffer, sparseQueue);
    TlasPtr tlas = prepareTopAccStructure(vk, device, allocator, *cmdBuffer, sparseQueue, bottoms);
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    const uint32_t queryCount = m_params->blasCount + 1;
    std::vector<VkAccelerationStructureKHR> handles(queryCount);
    handles[0] = *tlas->getPtr();
    std::transform(bottoms.begin(), bottoms.end(), std::next(handles.begin()),
                   [](const BlasPtr &blas) { return *blas->getPtr(); });

    // only the first queryCount elements are results from ACCELERATION_STRUCTURE_SIZE queries.
    bool allBitsAvailable1                      = false;
    const std::vector<VkDeviceSize> sourceSizes = getStructureSizes(handles, allBitsAvailable1);

    std::vector<ASInterfacePtr> sourceStructures;
    sourceStructures.push_back(makeASInterfacePtr(tlas));
    for (BlasPtr blas : bottoms)
        sourceStructures.push_back(makeASInterfacePtr(blas));

    std::vector<ASInterfacePtr> copies = makeCopyOfStructures(sourceStructures, sourceSizes);
    std::transform(copies.begin(), copies.end(), handles.begin(),
                   [](const ASInterfacePtr &intf) { return intf->getPtr(); });

    bool allBitsAvailable2                    = false;
    const std::vector<VkDeviceSize> copySizes = getStructureSizes(handles, allBitsAvailable2);

    // verification
    if (m_params->queryAvailablityBit && (!allBitsAvailable1 || !allBitsAvailable2))
        return TestStatus::fail("Availability bits are 0");

    bool pass = true;
    for (uint32_t i = 0; pass && i < queryCount; ++i)
    {
        pass = sourceSizes.at(i) == copySizes.at(i);
    }

    return pass ? TestStatus::pass("") : TestStatus::fail("");
}

TestStatus QueryPoolResultsPointersInstance::iterate(void)
{
    const DeviceInterface &vk  = m_context.getDeviceInterface();
    const VkDevice device      = m_context.getDevice();
    const uint32_t familyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue        = m_context.getUniversalQueue();
    const VkQueue sparseQueue =
        m_params->accStructRes != ResourceResidency::TRADITIONAL ? m_context.getSparseQueue() : VK_NULL_HANDLE;
    Allocator &allocator = m_context.getDefaultAllocator();

    const Move<VkCommandPool> cmdPool =
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, familyIndex);
    const Move<VkCommandBuffer> cmdBuffer =
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vk, *cmdBuffer, 0);
    const std::vector<BlasPtr> bottoms = prepareBottomAccStructures(vk, device, allocator, *cmdBuffer, sparseQueue);
    TlasPtr tlas = prepareTopAccStructure(vk, device, allocator, *cmdBuffer, sparseQueue, bottoms);
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    // Bottom level pointer counts can only be queried for top level acceleration structures
    // (VUID-vkCmdWriteAccelerationStructuresPropertiesKHR-pAccelerationStructures-12425)
    const uint32_t queryCount = 1u;
    std::vector<VkAccelerationStructureKHR> handles{*tlas.get()->getPtr()};

    const VkQueryType queryType       = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_BOTTOM_LEVEL_POINTERS_KHR;
    Move<VkQueryPool> queryPoolCounts = makeQueryPool(vk, device, queryType, queryCount);

    de::MovePtr<BufferWithMemory> buffer;
    std::vector<VkDeviceSize> pointerCounts(queryCount, 123u);

    if (m_params->inVkBuffer)
    {
        const auto vci = makeBufferCreateInfo(queryCount * sizeof(VkDeviceSize), VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        buffer         = makeMovePtr<BufferWithMemory>(vk, device, allocator, vci,
                                               MemoryRequirement::Coherent | MemoryRequirement::HostVisible);
    }

    bool availabilityBitsSet = true;

    if (m_params->buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
    {
        beginCommandBuffer(vk, *cmdBuffer, 0);
        vk.cmdResetQueryPool(*cmdBuffer, *queryPoolCounts, 0, queryCount);
        vk.cmdWriteAccelerationStructuresPropertiesKHR(*cmdBuffer, queryCount, handles.data(), queryType,
                                                       *queryPoolCounts, 0);
        if (m_params->inVkBuffer)
        {
            vk.cmdCopyQueryPoolResults(*cmdBuffer, *queryPoolCounts, 0, queryCount, **buffer, 0 /*offset*/,
                                       sizeof(VkDeviceSize), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
        }
        endCommandBuffer(vk, *cmdBuffer);
        submitCommandsAndWait(vk, device, queue, *cmdBuffer);

        if (m_params->inVkBuffer)
        {
            Allocation &alloc = buffer->getAllocation();
            invalidateMappedMemoryRange(vk, device, alloc.getMemory(), alloc.getOffset(), VK_WHOLE_SIZE);
            auto rangeCounts = QueryPoolResultsCase::makeStdBeginEnd<VkDeviceSize>(alloc.getHostPtr(), queryCount);
            std::copy_n(rangeCounts.first, queryCount, pointerCounts.begin());
        }
        else
        {
            if (!m_params->queryAvailablityBit)
            {
                VK_CHECK(vk.getQueryPoolResults(
                    device, *queryPoolCounts, 0u, queryCount, queryCount * sizeof(VkDeviceSize), pointerCounts.data(),
                    sizeof(VkDeviceSize), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
            }
            else
            {
                std::vector<VkDeviceSize> pointerCountsWithAvailability(queryCount * 2u, 123u);
                VkResult res;
                do
                {
                    res = vk.getQueryPoolResults(
                        device, *queryPoolCounts, 0u, queryCount, queryCount * sizeof(VkDeviceSize) * 2u,
                        pointerCountsWithAvailability.data(), sizeof(VkDeviceSize) * 2u,
                        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
                } while (res != VK_SUCCESS);
                for (uint32_t i = 0; i < queryCount; ++i)
                {
                    pointerCounts[i] = pointerCountsWithAvailability[i * 2];
                    if (pointerCountsWithAvailability[i * 2 + 1] == 0)
                    {
                        availabilityBitsSet = false;
                        tcu::TestLog &log   = m_context.getTestContext().getLog();
                        log << tcu::TestLog::Message
                            << "vkGetQueryPoolResults() returned VK_SUCCESS but availability for query " << i
                            << "  is 0" << tcu::TestLog::EndMessage;
                    }
                }
            }
        }
    }
    else
    {
        vk.writeAccelerationStructuresPropertiesKHR(device, queryCount, handles.data(), queryType,
                                                    queryCount * sizeof(VkDeviceSize), pointerCounts.data(),
                                                    sizeof(VkDeviceSize));
    }

    // verification
    const std::vector<VkDeviceSize> inSizes = tlas->getSerializingSizes(vk, device, queue, familyIndex);
    SerialStorage storage(vk, device, allocator, m_params->buildType, inSizes[0]);

    beginCommandBuffer(vk, *cmdBuffer, 0);
    tlas->serialize(vk, device, *cmdBuffer, &storage);
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    const SerialStorage::AccelerationStructureHeader *header = storage.getASHeader();

    if (m_params->queryAvailablityBit && !availabilityBitsSet)
        return TestStatus::fail("Availability bits are 0");

    const bool pass = (header->handleCount == pointerCounts[0]); // must be the same as bottoms.size()

    return pass ? TestStatus::pass("") : TestStatus::fail("");
}

struct CopyWithinPipelineParams
{
    enum class Type
    {
        StageASCopyBit,
        StageAllTransferBit,
        AccessSBTReadBit
    } type;
    uint32_t width;
    uint32_t height;
    VkAccelerationStructureBuildTypeKHR build;
    ResourceResidency resResidency;
};
typedef de::SharedPtr<const CopyWithinPipelineParams> CopyWithinPipelineParamsPtr;

class CopyWithinPipelineInstance : public TestInstance
{
public:
    using TlasPtr = de::SharedPtr<TopLevelAccelerationStructure>;
    using BlasPtr = de::SharedPtr<BottomLevelAccelerationStructure>;

    CopyWithinPipelineInstance(Context &context, CopyWithinPipelineParamsPtr params)
        : TestInstance(context)
        , vk(context.getDeviceInterface())
        , device(context.getDevice())
        , allocator(context.getDefaultAllocator())
        , rgenShader(createShaderModule(vk, device, context.getBinaryCollection().get("rgen")))
        , chitShader(createShaderModule(vk, device, context.getBinaryCollection().get("chit")))
        , missShader(createShaderModule(vk, device, context.getBinaryCollection().get("miss")))
        , m_params(params)
        , m_format(VK_FORMAT_R32G32B32A32_SFLOAT)
    {
    }

protected:
    const DeviceInterface &vk;
    const VkDevice device;
    Allocator &allocator;
    Move<VkShaderModule> rgenShader;
    Move<VkShaderModule> chitShader;
    Move<VkShaderModule> missShader;
    CopyWithinPipelineParamsPtr m_params;
    VkFormat m_format;
};

class CopyBlasInstance : public CopyWithinPipelineInstance
{
public:
    CopyBlasInstance(Context &context, CopyWithinPipelineParamsPtr params) : CopyWithinPipelineInstance(context, params)
    {
    }
    TestStatus iterate(void) override;
    auto getRefImage(BlasPtr blas) const -> de::MovePtr<BufferWithMemory>;
};

class CopySBTInstance : public CopyWithinPipelineInstance
{
public:
    CopySBTInstance(Context &context, CopyWithinPipelineParamsPtr params) : CopyWithinPipelineInstance(context, params)
    {
    }
    TestStatus iterate(void) override;
    auto getBufferSizeForSBT(const uint32_t &groupCount, const uint32_t &shaderGroupHandleSize,
                             const uint32_t &shaderGroupBaseAlignment) const -> VkDeviceSize;
    auto getBufferForSBT(const uint32_t &groupCount, const uint32_t &shaderGroupHandleSize,
                         const uint32_t &shaderGroupBaseAlignment) const -> de::MovePtr<BufferWithMemory>;
};

class PipelineStageASCase : public TestCase
{
public:
    PipelineStageASCase(TestContext &ctx, const char *name, CopyWithinPipelineParamsPtr params)
        : TestCase(ctx, name)
        , m_params(params)
    {
    }
    void initPrograms(SourceCollections &programs) const override;
    void checkSupport(Context &context) const override;
    TestInstance *createInstance(Context &context) const override;

private:
    CopyWithinPipelineParamsPtr m_params;
};

namespace u
{
namespace details
{
template <class X, class Y>
struct BarrierMaker
{
    const X &m_x;
    BarrierMaker(const X &x) : m_x(x)
    {
    }
    uint32_t count() const
    {
        return 1;
    }
    const X *pointer() const
    {
        return &m_x;
    }
};
template <class Y>
struct BarrierMaker<std::false_type, Y>
{
    BarrierMaker(const std::false_type &)
    {
    }
    uint32_t count() const
    {
        return 0;
    }
    Y *pointer() const
    {
        return nullptr;
    }
};
template <class Z, uint32_t N>
struct BarrierMaker<const Z[N], Z>
{
    const Z (&m_a)[N];
    BarrierMaker(const Z (&a)[N]) : m_a(a)
    {
    }
    uint32_t count() const
    {
        return N;
    }
    const Z *pointer() const
    {
        return m_a;
    }
};
template <class Mem, class Buf, class Img, class Exp>
struct Sel
{
    typedef typename std::remove_cv<Mem>::type t_Mem;
    typedef typename std::remove_cv<Buf>::type t_Buf;
    typedef typename std::remove_cv<Img>::type t_Img;
    typedef std::integral_constant<uint32_t, 0> index0;
    typedef std::integral_constant<uint32_t, 1> index1;
    typedef std::integral_constant<uint32_t, 2> index2;
    typedef std::integral_constant<uint32_t, 3> index3;
    using isMem = std::is_same<t_Mem, Exp>;
    using isBuf = std::is_same<t_Buf, Exp>;
    using isImg = std::is_same<t_Img, Exp>;
    template <bool B, class T, class F>
    using choose = typename std::conditional<B, T, F>::type;
    typedef choose<isMem::value, BarrierMaker<Mem, Exp>,
                   choose<isBuf::value, BarrierMaker<Buf, Exp>,
                          choose<isImg::value, BarrierMaker<Img, Exp>, BarrierMaker<std::false_type, Exp>>>>
        type;
    typedef choose<isMem::value, index0, choose<isBuf::value, index1, choose<isImg::value, index2, index3>>> index;
};
} // namespace details
constexpr std::false_type NoneBarriers{};
/**
 * @brief    Helper function that makes and populates VkDependencyInfoKHR structure.
 * @param    barriers1 - any of VkMemoryBarrier2KHR, VkBufferMemoryBarrier2KHR or VkImageMemoryBarrier2KHR (mandatory param)
 * @param    barriers2 - any of VkMemoryBarrier2KHR, VkBufferMemoryBarrier2KHR or VkImageMemoryBarrier2KHR (optional param)
 * @param    barriers2 - any of VkMemoryBarrier2KHR, VkBufferMemoryBarrier2KHR or VkImageMemoryBarrier2KHR (optional param)
 * @note    The order of the parameters does not matter.
 */
template <class Barriers1, class Barriers2 = std::false_type, class Barriers3 = std::false_type>
VkDependencyInfoKHR makeDependency(const Barriers1 &barriers1, const Barriers2 &barriers2 = NoneBarriers,
                                   const Barriers3 &barriers3 = NoneBarriers)
{
    auto args               = std::forward_as_tuple(barriers1, barriers2, barriers3, std::false_type());
    const uint32_t memIndex = details::Sel<Barriers1, Barriers2, Barriers3, VkMemoryBarrier2KHR>::index::value;
    const uint32_t bufIndex = details::Sel<Barriers1, Barriers2, Barriers3, VkBufferMemoryBarrier2KHR>::index::value;
    const uint32_t imgIndex = details::Sel<Barriers1, Barriers2, Barriers3, VkImageMemoryBarrier2KHR>::index::value;
    typedef typename details::Sel<Barriers1, Barriers2, Barriers3, VkMemoryBarrier2KHR>::type memType;
    typedef typename details::Sel<Barriers1, Barriers2, Barriers3, VkBufferMemoryBarrier2KHR>::type bufType;
    typedef typename details::Sel<Barriers1, Barriers2, Barriers3, VkImageMemoryBarrier2KHR>::type imgType;
    return {
        VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR,       // VkStructureType sType;
        nullptr,                                     // const void* pNext;
        VK_DEPENDENCY_BY_REGION_BIT,                 // VkDependencyFlags dependencyFlags;
        memType(std::get<memIndex>(args)).count(),   // uint32_t memoryBarrierCount;
        memType(std::get<memIndex>(args)).pointer(), // const VkMemoryBarrier2KHR* pMemoryBarriers;
        bufType(std::get<bufIndex>(args)).count(),   // uint32_t bufferMemoryBarrierCount;
        bufType(std::get<bufIndex>(args)).pointer(), // const VkBufferMemoryBarrier2KHR* pBufferMemoryBarriers;
        imgType(std::get<imgIndex>(args)).count(),   // uint32_t imageMemoryBarrierCount;
        imgType(std::get<imgIndex>(args)).pointer()  // const VkImageMemoryBarrier2KHR* pImageMemoryBarriers;
    };
}
} // namespace u

TestInstance *PipelineStageASCase::createInstance(Context &context) const
{
    de::MovePtr<TestInstance> instance;
    switch (m_params->type)
    {
    case CopyWithinPipelineParams::Type::StageASCopyBit:
    case CopyWithinPipelineParams::Type::StageAllTransferBit:
        instance = makeMovePtr<CopyBlasInstance>(context, m_params);
        break;
    case CopyWithinPipelineParams::Type::AccessSBTReadBit:
        instance = makeMovePtr<CopySBTInstance>(context, m_params);
        break;
    }
    return instance.release();
}

void PipelineStageASCase::initPrograms(SourceCollections &programs) const
{
    const vk::ShaderBuildOptions buildOptions(programs.usedVulkanVersion, vk::SPIRV_VERSION_1_4, 0u, true);
    const char endl = '\n';

    {
        std::stringstream str;
        str << "#version 460 core" << endl
            << "#extension GL_EXT_ray_tracing : require" << endl
            << "layout(location = 0) rayPayloadEXT vec4 payload;" << endl
            << "layout(rgba32f, set = 0, binding = 0) uniform image2D result;" << endl
            << "layout(set = 0, binding = 1) uniform accelerationStructureEXT topLevelAS;" << endl
            << "void main()" << endl
            << "{" << endl
            << "  float rx           = (float(gl_LaunchIDEXT.x) + 0.5) / float(gl_LaunchSizeEXT.x);" << endl
            << "  float ry           = (float(gl_LaunchIDEXT.y) + 0.5) / float(gl_LaunchSizeEXT.y);" << endl
            << "  payload            = vec4(0.5, 0.5, 0.5, 1.0);" << endl
            << "  vec3  orig         = vec3(rx, ry, 1.0);" << endl
            << "  vec3  dir          = vec3(0.0, 0.0, -1.0);" << endl
            << "  traceRayEXT(topLevelAS, gl_RayFlagsNoneEXT, 0xFFu, 0, 0, 0, orig, 0.0, dir, 2.0, 0);" << endl
            << "  imageStore(result, ivec2(gl_LaunchIDEXT.xy), payload);" << endl
            << "}";
        str.flush();
        programs.glslSources.add("rgen") << glu::RaygenSource(str.str()) << buildOptions;
    }

    {
        std::stringstream str;
        str << "#version 460 core" << endl
            << "#extension GL_EXT_ray_tracing : require" << endl
            << "layout(location = 0) rayPayloadInEXT vec4 payload;" << endl
            << "void main()" << endl
            << "{" << endl
            << "  payload = vec4(0.0, 1.0, 0.0, 1.0);" << endl
            << "}";
        str.flush();
        programs.glslSources.add("chit") << glu::ClosestHitSource(str.str()) << buildOptions;
    }

    {
        std::stringstream str;
        str << "#version 460 core" << endl
            << "#extension GL_EXT_ray_tracing : require" << endl
            << "layout(location = 0) rayPayloadInEXT vec4 payload;" << endl
            << "void main()" << endl
            << "{" << endl
            << "  payload = vec4(1.0, 0.0, 0.0, 1.0);" << endl
            << "}";
        str.flush();
        programs.glslSources.add("miss") << glu::MissSource(str.str()) << buildOptions;
    }
}

void PipelineStageASCase::checkSupport(Context &context) const
{
    context.requireInstanceFunctionality(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
    context.requireDeviceFunctionality(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
    context.requireDeviceFunctionality(VK_KHR_RAY_TRACING_MAINTENANCE_1_EXTENSION_NAME);
    context.requireDeviceFunctionality(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
    context.requireDeviceFunctionality(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);

    const VkPhysicalDeviceAccelerationStructureFeaturesKHR &accelerationStructureFeaturesKHR =
        context.getAccelerationStructureFeatures();
    if (m_params->build == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR &&
        accelerationStructureFeaturesKHR.accelerationStructureHostCommands == false)
        TCU_THROW(NotSupportedError,
                  "Requires VkPhysicalDeviceAccelerationStructureFeaturesKHR::accelerationStructureHostCommands");

    const VkPhysicalDeviceRayTracingMaintenance1FeaturesKHR &maintenance1FeaturesKHR =
        context.getRayTracingMaintenance1Features();
    if (maintenance1FeaturesKHR.rayTracingMaintenance1 == VK_FALSE)
        TCU_THROW(NotSupportedError,
                  "Requires VkPhysicalDeviceRayTracingMaintenance1FeaturesKHR::rayTracingMaintenance1");

    const VkPhysicalDeviceSynchronization2FeaturesKHR &synchronization2Features = context.getSynchronization2Features();
    if (synchronization2Features.synchronization2 == VK_FALSE)
        TCU_THROW(NotSupportedError, "Requires VkPhysicalDeviceSynchronization2FeaturesKHR::synchronization2");

    if (m_params->type != CopyWithinPipelineParams::Type::AccessSBTReadBit)
    {
        context.requireDeviceFunctionality(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
        const VkPhysicalDevicePushDescriptorPropertiesKHR &pushDescriptorProperties =
            context.getPushDescriptorProperties();
        if (pushDescriptorProperties.maxPushDescriptors < 32)
            TCU_THROW(NotSupportedError, "Requires VK_KHR_push_descriptor extension");
    }

    // Check support for sparse binding resources
    if ((m_params->resResidency == ResourceResidency::SPARSE_BINDING) &&
        (context.getDeviceFeatures().sparseBinding == VK_FALSE))
    {
        TCU_THROW(NotSupportedError, "sparseBinding feature is not supported");
    }
}

auto CopyBlasInstance::getRefImage(BlasPtr blas) const -> de::MovePtr<BufferWithMemory>
{
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue             = m_context.getUniversalQueue();

    const de::MovePtr<RayTracingProperties> rtProps =
        makeRayTracingProperties(m_context.getInstanceInterface(), m_context.getPhysicalDevice());
    const uint32_t shaderGroupHandleSize    = rtProps->getShaderGroupHandleSize();
    const uint32_t shaderGroupBaseAlignment = rtProps->getShaderGroupBaseAlignment();

    const VkImageCreateInfo imageCreateInfo = makeImageCreateInfo(m_params->width, m_params->height, m_format);
    const VkImageSubresourceRange imageSubresourceRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0, 1u);
    const de::MovePtr<ImageWithMemory> image =
        makeMovePtr<ImageWithMemory>(vk, device, allocator, imageCreateInfo, MemoryRequirement::Any);
    const Move<VkImageView> view =
        makeImageView(vk, device, **image, VK_IMAGE_VIEW_TYPE_2D, m_format, imageSubresourceRange);

    const uint32_t bufferSize = (m_params->width * m_params->height * mapVkFormat(m_format).getPixelSize());
    const VkBufferCreateInfo bufferCreateInfo = makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    de::MovePtr<BufferWithMemory> buffer =
        makeMovePtr<BufferWithMemory>(vk, device, allocator, bufferCreateInfo, MemoryRequirement::HostVisible);

    const VkImageSubresourceLayers imageSubresourceLayers =
        makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const VkBufferImageCopy bufferCopyImageRegion =
        makeBufferImageCopy(makeExtent3D(m_params->width, m_params->height, 1u), imageSubresourceLayers);

    de::MovePtr<RayTracingPipeline> rtPipeline = makeMovePtr<RayTracingPipeline>();
    rtPipeline->addShader(VK_SHADER_STAGE_RAYGEN_BIT_KHR, *rgenShader, 0);
    rtPipeline->addShader(VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, *chitShader, 1);
    rtPipeline->addShader(VK_SHADER_STAGE_MISS_BIT_KHR, *missShader, 2);

    const Move<VkDescriptorPool> descriptorPool =
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2)
            .addType(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 2)
            .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
    const Move<VkDescriptorSetLayout> descriptorSetLayout =
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, ALL_RAY_TRACING_STAGES)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, ALL_RAY_TRACING_STAGES)
            .build(vk, device);
    const Move<VkDescriptorSet> descriptorSet = makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayout);

    const Move<VkPipelineLayout> pipelineLayout = makePipelineLayout(vk, device, *descriptorSetLayout);
    Move<VkPipeline> pipeline                   = rtPipeline->createPipeline(vk, device, *pipelineLayout);

    de::MovePtr<BufferWithMemory> rgenSbt = rtPipeline->createShaderBindingTable(
        vk, device, *pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 0, 1);
    VkStridedDeviceAddressRegionKHR rgenRegion = makeStridedDeviceAddressRegionKHR(
        getBufferDeviceAddress(vk, device, **rgenSbt, 0), shaderGroupHandleSize, shaderGroupHandleSize);
    de::MovePtr<BufferWithMemory> chitSbt = rtPipeline->createShaderBindingTable(
        vk, device, *pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 1, 1);
    VkStridedDeviceAddressRegionKHR chitRegion = makeStridedDeviceAddressRegionKHR(
        getBufferDeviceAddress(vk, device, **chitSbt, 0), shaderGroupHandleSize, shaderGroupHandleSize);
    de::MovePtr<BufferWithMemory> missSbt = rtPipeline->createShaderBindingTable(
        vk, device, *pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 2, 1);
    VkStridedDeviceAddressRegionKHR missRegion = makeStridedDeviceAddressRegionKHR(
        getBufferDeviceAddress(vk, device, **missSbt, 0), shaderGroupHandleSize, shaderGroupHandleSize);
    const VkStridedDeviceAddressRegionKHR callRegion = makeStridedDeviceAddressRegionKHR(VkDeviceAddress(0), 0, 0);

    const VkClearValue clearValue = {{{0.1f, 0.2f, 0.3f, 0.4f}}};

    const VkImageMemoryBarrier2KHR preClearImageImageBarrier = makeImageMemoryBarrier2(
        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT_KHR, 0, VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR,
        VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, **image,
        imageSubresourceRange, queueFamilyIndex, queueFamilyIndex);
    const VkImageMemoryBarrier2KHR postClearImageImageBarrier =
        makeImageMemoryBarrier2(VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
                                VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT_KHR,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, **image,
                                imageSubresourceRange, queueFamilyIndex, queueFamilyIndex);
    const VkDependencyInfoKHR preClearImageDependency  = u::makeDependency(preClearImageImageBarrier);
    const VkDependencyInfoKHR postClearImageDependency = u::makeDependency(postClearImageImageBarrier);

    const VkImageMemoryBarrier2KHR postTraceRaysImageBarrier = makeImageMemoryBarrier2(
        VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
        VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_READ_BIT_KHR, VK_IMAGE_LAYOUT_GENERAL,
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, **image, imageSubresourceRange, queueFamilyIndex, queueFamilyIndex);
    const VkImageMemoryBarrier2KHR postCopyImageImageBarrier = makeImageMemoryBarrier2(
        VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_HOST_BIT_KHR,
        VK_ACCESS_2_HOST_READ_BIT_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        **image, imageSubresourceRange, queueFamilyIndex, queueFamilyIndex);
    const VkDependencyInfoKHR postTraceRaysDependency = u::makeDependency(postTraceRaysImageBarrier);
    // The image barrier does not cover the buffer written by the copy, which the host reads afterwards.
    const VkMemoryBarrier2KHR postCopyImageMemoryBarrier =
        makeMemoryBarrier2(VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
                           VK_PIPELINE_STAGE_2_HOST_BIT_KHR, VK_ACCESS_2_HOST_READ_BIT_KHR);
    const VkDependencyInfoKHR postCopyImageDependency =
        u::makeDependency(postCopyImageMemoryBarrier, postCopyImageImageBarrier);

    const Move<VkCommandPool> cmdPool =
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex);
    const Move<VkCommandBuffer> cmdBuffer =
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    AccelerationStructBufferProperties bufferProps;
    bufferProps.props.residency = m_params->resResidency;
    bufferProps.props.queue =
        m_params->resResidency != ResourceResidency::TRADITIONAL ? m_context.getSparseQueue() : VK_NULL_HANDLE;

    auto tlas = makeTopLevelAccelerationStructure();
    tlas->setBuildType(m_params->build);
    tlas->setInstanceCount(1);
    tlas->addInstance(blas, identityMatrix3x4, 0, (~0u), 0, VkGeometryInstanceFlagsKHR(0));
    beginCommandBuffer(vk, *cmdBuffer);
    tlas->createAndBuild(vk, device, *cmdBuffer, allocator, bufferProps);
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    const VkDescriptorImageInfo descriptorImageInfo =
        makeDescriptorImageInfo(VkSampler(), *view, VK_IMAGE_LAYOUT_GENERAL);
    const VkWriteDescriptorSetAccelerationStructureKHR writeDescriptorTlas{
        VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, //  VkStructureType sType;
        nullptr,                                                           //  const void* pNext;
        1,                                                                 //  uint32_t accelerationStructureCount;
        tlas->getPtr() //  const VkAccelerationStructureKHR* pAccelerationStructures;
    };

    DescriptorSetUpdateBuilder()
        .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                     VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &descriptorImageInfo)
        .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u),
                     VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, &writeDescriptorTlas)
        .update(vk, device);

    beginCommandBuffer(vk, *cmdBuffer);
    vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipeline);
    vk.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipelineLayout, 0, 1,
                             &descriptorSet.get(), 0, nullptr);
    vk.cmdPipelineBarrier2(*cmdBuffer, &preClearImageDependency);
    vk.cmdClearColorImage(*cmdBuffer, **image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearValue.color, 1,
                          &imageSubresourceRange);
    vk.cmdPipelineBarrier2(*cmdBuffer, &postClearImageDependency);
    cmdTraceRays(vk, *cmdBuffer,
                 &rgenRegion, // rgen
                 &missRegion, // miss
                 &chitRegion, // hit
                 &callRegion, // call
                 m_params->width, m_params->height, 1);
    vk.cmdPipelineBarrier2(*cmdBuffer, &postTraceRaysDependency);
    vk.cmdCopyImageToBuffer(*cmdBuffer, **image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, **buffer, 1u,
                            &bufferCopyImageRegion);
    vk.cmdPipelineBarrier2(*cmdBuffer, &postCopyImageDependency);
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    invalidateMappedMemoryRange(vk, device, buffer->getAllocation().getMemory(), buffer->getAllocation().getOffset(),
                                bufferSize);

    return buffer;
}

TestStatus CopyBlasInstance::iterate(void)
{
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue             = m_context.getUniversalQueue();

    const de::MovePtr<RayTracingProperties> rtProps =
        makeRayTracingProperties(m_context.getInstanceInterface(), m_context.getPhysicalDevice());
    const uint32_t shaderGroupHandleSize    = rtProps->getShaderGroupHandleSize();
    const uint32_t shaderGroupBaseAlignment = rtProps->getShaderGroupBaseAlignment();

    const VkImageCreateInfo imageCreateInfo = makeImageCreateInfo(m_params->width, m_params->height, m_format);
    const VkImageSubresourceRange imageSubresourceRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0, 1u);
    const de::MovePtr<ImageWithMemory> image =
        makeMovePtr<ImageWithMemory>(vk, device, allocator, imageCreateInfo, MemoryRequirement::Any);
    const Move<VkImageView> view =
        makeImageView(vk, device, **image, VK_IMAGE_VIEW_TYPE_2D, m_format, imageSubresourceRange);

    const uint32_t bufferSize = (m_params->width * m_params->height * mapVkFormat(m_format).getPixelSize());
    const VkBufferCreateInfo bufferCreateInfo = makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    de::MovePtr<BufferWithMemory> resultImageBuffer =
        makeMovePtr<BufferWithMemory>(vk, device, allocator, bufferCreateInfo, MemoryRequirement::HostVisible);

    const VkImageSubresourceLayers imageSubresourceLayers =
        makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const VkBufferImageCopy bufferCopyImageRegion =
        makeBufferImageCopy(makeExtent3D(m_params->width, m_params->height, 1u), imageSubresourceLayers);

    de::MovePtr<RayTracingPipeline> rtPipeline = makeMovePtr<RayTracingPipeline>();
    rtPipeline->addShader(VK_SHADER_STAGE_RAYGEN_BIT_KHR, *rgenShader, 0);
    rtPipeline->addShader(VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, *chitShader, 1);
    rtPipeline->addShader(VK_SHADER_STAGE_MISS_BIT_KHR, *missShader, 2);

    const Move<VkDescriptorSetLayout> descriptorSetLayout =
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, ALL_RAY_TRACING_STAGES)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, ALL_RAY_TRACING_STAGES)
            .build(vk, device, VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR);

    const Move<VkPipelineLayout> pipelineLayout = makePipelineLayout(vk, device, *descriptorSetLayout);
    Move<VkPipeline> pipeline                   = rtPipeline->createPipeline(vk, device, *pipelineLayout);

    de::MovePtr<BufferWithMemory> rgenSbt = rtPipeline->createShaderBindingTable(
        vk, device, *pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 0, 1);
    VkStridedDeviceAddressRegionKHR rgenRegion = makeStridedDeviceAddressRegionKHR(
        getBufferDeviceAddress(vk, device, **rgenSbt, 0), shaderGroupHandleSize, shaderGroupHandleSize);
    de::MovePtr<BufferWithMemory> chitSbt = rtPipeline->createShaderBindingTable(
        vk, device, *pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 1, 1);
    VkStridedDeviceAddressRegionKHR chitRegion = makeStridedDeviceAddressRegionKHR(
        getBufferDeviceAddress(vk, device, **chitSbt, 0), shaderGroupHandleSize, shaderGroupHandleSize);
    de::MovePtr<BufferWithMemory> missSbt = rtPipeline->createShaderBindingTable(
        vk, device, *pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 2, 1);
    VkStridedDeviceAddressRegionKHR missRegion = makeStridedDeviceAddressRegionKHR(
        getBufferDeviceAddress(vk, device, **missSbt, 0), shaderGroupHandleSize, shaderGroupHandleSize);
    const VkStridedDeviceAddressRegionKHR callRegion = makeStridedDeviceAddressRegionKHR(VkDeviceAddress(0), 0, 0);

    const VkClearValue clearValue = {{{0.1f, 0.2f, 0.3f, 0.4f}}};

    const VkImageMemoryBarrier2KHR preClearImageImageBarrier = makeImageMemoryBarrier2(
        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT_KHR, 0, VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR,
        VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, **image,
        imageSubresourceRange, queueFamilyIndex, queueFamilyIndex);
    const VkImageMemoryBarrier2KHR postClearImageImageBarrier =
        makeImageMemoryBarrier2(VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
                                VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT_KHR,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, **image,
                                imageSubresourceRange, queueFamilyIndex, queueFamilyIndex);
    const VkDependencyInfoKHR preClearImageDependency  = u::makeDependency(preClearImageImageBarrier);
    const VkDependencyInfoKHR postClearImageDependency = u::makeDependency(postClearImageImageBarrier);

    const VkImageMemoryBarrier2KHR postTraceRaysImageBarrier = makeImageMemoryBarrier2(
        VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
        VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_READ_BIT_KHR, VK_IMAGE_LAYOUT_GENERAL,
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, **image, imageSubresourceRange, queueFamilyIndex, queueFamilyIndex);
    const VkImageMemoryBarrier2KHR postCopyImageImageBarrier = makeImageMemoryBarrier2(
        VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_HOST_BIT_KHR,
        VK_ACCESS_2_HOST_READ_BIT_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        **image, imageSubresourceRange, queueFamilyIndex, queueFamilyIndex);
    const VkDependencyInfoKHR postTraceRaysDependency = u::makeDependency(postTraceRaysImageBarrier);
    // The image barrier does not cover the buffer written by the copy, which the host reads afterwards.
    const VkMemoryBarrier2KHR postCopyImageMemoryBarrier =
        makeMemoryBarrier2(VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
                           VK_PIPELINE_STAGE_2_HOST_BIT_KHR, VK_ACCESS_2_HOST_READ_BIT_KHR);
    const VkDependencyInfoKHR postCopyImageDependency =
        u::makeDependency(postCopyImageMemoryBarrier, postCopyImageImageBarrier);
    const VkPipelineStageFlags2KHR srcStageMask     = m_params->type == CopyWithinPipelineParams::Type::StageASCopyBit ?
                                                          VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_COPY_BIT_KHR :
                                                          VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT_KHR;
    const VkMemoryBarrier2KHR copyBlasMemoryBarrier = makeMemoryBarrier2(
        srcStageMask, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
        VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
    const VkDependencyInfoKHR copyBlasDependency = u::makeDependency(copyBlasMemoryBarrier);

    const Move<VkCommandPool> cmdPool =
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex);
    const Move<VkCommandBuffer> cmdBuffer =
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    std::vector<VkDeviceSize> blasSize(1);
    BlasPtr blas1(makeBottomLevelAccelerationStructure().release());

    AccelerationStructBufferProperties bufferProps;
    bufferProps.props.residency = m_params->resResidency;
    bufferProps.props.queue =
        m_params->resResidency != ResourceResidency::TRADITIONAL ? m_context.getSparseQueue() : VK_NULL_HANDLE;

    // After this block the blas1 stays on device or host respectively to its build type.
    // Once it is created it is asked for the serialization size that will be used for a
    // creation of an empty blas2. Probably this size will be bigger than it is needed but
    // one thing that is important is it must not be less.
    {
        const VkQueryType query         = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR;
        Move<VkQueryPool> queryPoolSize = makeQueryPool(vk, device, query, 1);
        beginCommandBuffer(vk, *cmdBuffer);
        blas1->setBuildType(m_params->build);
        blas1->setGeometryData({{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}}, true, VK_GEOMETRY_OPAQUE_BIT_KHR);
        blas1->createAndBuild(vk, device, *cmdBuffer, allocator, bufferProps);
        queryAccelerationStructureSize(vk, device, *cmdBuffer, {*blas1->getPtr()}, m_params->build, *queryPoolSize,
                                       query, 0u, blasSize);
        endCommandBuffer(vk, *cmdBuffer);
        submitCommandsAndWait(vk, device, queue, *cmdBuffer);
        if (m_params->build == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
        {
            VK_CHECK(vk.getQueryPoolResults(device, *queryPoolSize, 0u, 1, sizeof(VkDeviceSize), blasSize.data(),
                                            sizeof(VkDeviceSize), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
        }
    }

    de::MovePtr<BufferWithMemory> referenceImageBuffer = getRefImage(blas1);

    // Create blas2 as empty struct
    BlasPtr blas2(makeBottomLevelAccelerationStructure().release());
    blas2->create(vk, device, allocator, bufferProps, blasSize[0]);

    auto tlas = makeTopLevelAccelerationStructure();
    tlas->setBuildType(m_params->build);
    tlas->setInstanceCount(1);
    tlas->addInstance(blas2, identityMatrix3x4, 0, (~0u), 0, VkGeometryInstanceFlagsKHR(0));

    const VkCopyAccelerationStructureInfoKHR copyBlasInfo{
        VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR, // VkStructureType sType;
        nullptr,                                                // const void* pNext;
        *blas1->getPtr(),                                       // VkAccelerationStructureKHR src;
        *blas2->getPtr(),                                       // VkAccelerationStructureKHR dst;
        VK_COPY_ACCELERATION_STRUCTURE_MODE_CLONE_KHR           // VkCopyAccelerationStructureModeKHR mode;
    };

    beginCommandBuffer(vk, *cmdBuffer);
    vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipeline);

    if (m_params->build == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
    {
        vk.cmdCopyAccelerationStructureKHR(*cmdBuffer, &copyBlasInfo);
        vk.cmdPipelineBarrier2(*cmdBuffer, &copyBlasDependency);
    }
    else
        VK_CHECK(vk.copyAccelerationStructureKHR(device, VK_NULL_HANDLE, &copyBlasInfo));

    tlas->createAndBuild(vk, device, *cmdBuffer, allocator, bufferProps);

    const VkDescriptorImageInfo descriptorImageInfo =
        makeDescriptorImageInfo(VkSampler(), *view, VK_IMAGE_LAYOUT_GENERAL);
    const VkWriteDescriptorSetAccelerationStructureKHR writeDescriptorTlas{
        VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, //  VkStructureType sType;
        nullptr,                                                           //  const void* pNext;
        1,                                                                 //  uint32_t accelerationStructureCount;
        tlas->getPtr() //  const VkAccelerationStructureKHR* pAccelerationStructures;
    };

    DescriptorSetUpdateBuilder()
        .writeSingle(VkDescriptorSet(), DescriptorSetUpdateBuilder::Location::binding(0u),
                     VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &descriptorImageInfo)
        .writeSingle(VkDescriptorSet(), DescriptorSetUpdateBuilder::Location::binding(1u),
                     VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, &writeDescriptorTlas)
        .updateWithPush(vk, *cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipelineLayout, 0, 0, 2);

    vk.cmdPipelineBarrier2(*cmdBuffer, &preClearImageDependency);
    vk.cmdClearColorImage(*cmdBuffer, **image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearValue.color, 1,
                          &imageSubresourceRange);
    vk.cmdPipelineBarrier2(*cmdBuffer, &postClearImageDependency);

    cmdTraceRays(vk, *cmdBuffer,
                 &rgenRegion, // rgen
                 &missRegion, // miss
                 &chitRegion, // hit
                 &callRegion, // call
                 m_params->width, m_params->height, 1);

    vk.cmdPipelineBarrier2(*cmdBuffer, &postTraceRaysDependency);
    vk.cmdCopyImageToBuffer(*cmdBuffer, **image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, **resultImageBuffer, 1u,
                            &bufferCopyImageRegion);
    vk.cmdPipelineBarrier2(*cmdBuffer, &postCopyImageDependency);

    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    invalidateMappedMemoryRange(vk, device, resultImageBuffer->getAllocation().getMemory(),
                                resultImageBuffer->getAllocation().getOffset(), bufferSize);

    const void *referenceImageData = referenceImageBuffer->getAllocation().getHostPtr();
    const void *resultImageData    = resultImageBuffer->getAllocation().getHostPtr();

    return (std::memcmp(referenceImageData, resultImageData, bufferSize) == 0) ?
               TestStatus::pass("") :
               TestStatus::fail("Reference and result images differ");
}

VkDeviceSize CopySBTInstance::getBufferSizeForSBT(const uint32_t &groupCount, const uint32_t &shaderGroupHandleSize,
                                                  const uint32_t &shaderGroupBaseAlignment) const
{
    DE_UNREF(shaderGroupBaseAlignment);
    return (groupCount * deAlign32(shaderGroupHandleSize, shaderGroupHandleSize));
}

de::MovePtr<BufferWithMemory> CopySBTInstance::getBufferForSBT(const uint32_t &groupCount,
                                                               const uint32_t &shaderGroupHandleSize,
                                                               const uint32_t &shaderGroupBaseAlignment) const
{
    const VkDeviceSize sbtSize = getBufferSizeForSBT(groupCount, shaderGroupHandleSize, shaderGroupBaseAlignment);
    const VkBufferUsageFlags sbtFlags = VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                        VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR |
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    const VkBufferCreateInfo sbtCreateInfo = makeBufferCreateInfo(sbtSize, sbtFlags);
    const MemoryRequirement sbtMemRequirements =
        MemoryRequirement::HostVisible | MemoryRequirement::Coherent | MemoryRequirement::DeviceAddress;

    return makeMovePtr<BufferWithMemory>(vk, device, allocator, sbtCreateInfo, sbtMemRequirements);
}

TestStatus CopySBTInstance::iterate(void)
{
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue             = m_context.getUniversalQueue();

    const de::MovePtr<RayTracingProperties> rtProps =
        makeRayTracingProperties(m_context.getInstanceInterface(), m_context.getPhysicalDevice());
    const uint32_t shaderGroupHandleSize    = rtProps->getShaderGroupHandleSize();
    const uint32_t shaderGroupBaseAlignment = rtProps->getShaderGroupBaseAlignment();

    const VkImageCreateInfo imageCreateInfo = makeImageCreateInfo(m_params->width, m_params->height, m_format);
    const VkImageSubresourceRange imageSubresourceRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0, 1u);
    const de::MovePtr<ImageWithMemory> image =
        makeMovePtr<ImageWithMemory>(vk, device, allocator, imageCreateInfo, MemoryRequirement::Any);
    const Move<VkImageView> view =
        makeImageView(vk, device, **image, VK_IMAGE_VIEW_TYPE_2D, m_format, imageSubresourceRange);

    const uint32_t bufferSize = (m_params->width * m_params->height * mapVkFormat(m_format).getPixelSize());
    const VkBufferCreateInfo bufferCreateInfo = makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    de::MovePtr<BufferWithMemory> referenceImageBuffer =
        makeMovePtr<BufferWithMemory>(vk, device, allocator, bufferCreateInfo, MemoryRequirement::HostVisible);
    de::MovePtr<BufferWithMemory> resultImageBuffer =
        makeMovePtr<BufferWithMemory>(vk, device, allocator, bufferCreateInfo, MemoryRequirement::HostVisible);

    const VkImageSubresourceLayers imageSubresourceLayers =
        makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const VkBufferImageCopy bufferCopyImageRegion =
        makeBufferImageCopy(makeExtent3D(m_params->width, m_params->height, 1u), imageSubresourceLayers);

    de::MovePtr<RayTracingPipeline> rtPipeline = makeMovePtr<RayTracingPipeline>();
    rtPipeline->addShader(VK_SHADER_STAGE_RAYGEN_BIT_KHR, *rgenShader, 0);
    rtPipeline->addShader(VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, *chitShader, 1);
    rtPipeline->addShader(VK_SHADER_STAGE_MISS_BIT_KHR, *missShader, 2);

    const Move<VkDescriptorPool> descriptorPool =
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
            .addType(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
            .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
    const Move<VkDescriptorSetLayout> descriptorSetLayout =
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, ALL_RAY_TRACING_STAGES)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, ALL_RAY_TRACING_STAGES)
            .build(vk, device);
    const Move<VkDescriptorSet> descriptorSet = makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayout);

    const Move<VkPipelineLayout> pipelineLayout = makePipelineLayout(vk, device, *descriptorSetLayout);
    Move<VkPipeline> pipeline                   = rtPipeline->createPipeline(vk, device, *pipelineLayout);

    de::MovePtr<BufferWithMemory> sourceRgenSbt = rtPipeline->createShaderBindingTable(
        vk, device, *pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 0, 1, VkBufferCreateFlags(0),
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    VkStridedDeviceAddressRegionKHR sourceRgenRegion = makeStridedDeviceAddressRegionKHR(
        getBufferDeviceAddress(vk, device, **sourceRgenSbt, 0), shaderGroupHandleSize, shaderGroupHandleSize);
    de::MovePtr<BufferWithMemory> copyRgenSbt = getBufferForSBT(1, shaderGroupHandleSize, shaderGroupBaseAlignment);
    VkStridedDeviceAddressRegionKHR copyRgenRegion = makeStridedDeviceAddressRegionKHR(
        getBufferDeviceAddress(vk, device, **copyRgenSbt, 0), shaderGroupHandleSize, shaderGroupHandleSize);
    de::MovePtr<BufferWithMemory> chitSbt = rtPipeline->createShaderBindingTable(
        vk, device, *pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 1, 1);
    VkStridedDeviceAddressRegionKHR chitRegion = makeStridedDeviceAddressRegionKHR(
        getBufferDeviceAddress(vk, device, **chitSbt, 0), shaderGroupHandleSize, shaderGroupHandleSize);
    de::MovePtr<BufferWithMemory> missSbt = rtPipeline->createShaderBindingTable(
        vk, device, *pipeline, allocator, shaderGroupHandleSize, shaderGroupBaseAlignment, 2, 1);
    VkStridedDeviceAddressRegionKHR missRegion = makeStridedDeviceAddressRegionKHR(
        getBufferDeviceAddress(vk, device, **missSbt, 0), shaderGroupHandleSize, shaderGroupHandleSize);
    const VkStridedDeviceAddressRegionKHR callRegion = makeStridedDeviceAddressRegionKHR(VkDeviceAddress(0), 0, 0);

    const VkClearValue clearValue = {{{0.1f, 0.2f, 0.3f, 0.4f}}};

    const VkImageMemoryBarrier2KHR preClearImageImageBarrier = makeImageMemoryBarrier2(
        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT_KHR, 0, VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR,
        VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, **image,
        imageSubresourceRange, queueFamilyIndex, queueFamilyIndex);
    const VkImageMemoryBarrier2KHR postClearImageImageBarrier =
        makeImageMemoryBarrier2(VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
                                VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT_KHR,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, **image,
                                imageSubresourceRange, queueFamilyIndex, queueFamilyIndex);
    const VkDependencyInfoKHR preClearImageDependency  = u::makeDependency(preClearImageImageBarrier);
    const VkDependencyInfoKHR postClearImageDependency = u::makeDependency(postClearImageImageBarrier);

    const VkImageMemoryBarrier2KHR postTraceRaysImageBarrier = makeImageMemoryBarrier2(
        VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
        VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_READ_BIT_KHR, VK_IMAGE_LAYOUT_GENERAL,
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, **image, imageSubresourceRange, queueFamilyIndex, queueFamilyIndex);
    const VkImageMemoryBarrier2KHR postCopyImageImageBarrier = makeImageMemoryBarrier2(
        VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_HOST_BIT_KHR,
        VK_ACCESS_2_HOST_READ_BIT_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        **image, imageSubresourceRange, queueFamilyIndex, queueFamilyIndex);
    const VkDependencyInfoKHR postTraceRaysDependency = u::makeDependency(postTraceRaysImageBarrier);
    // The image barrier does not cover the buffer written by the copy, which the host reads afterwards.
    const VkMemoryBarrier2KHR postCopyImageMemoryBarrier =
        makeMemoryBarrier2(VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
                           VK_PIPELINE_STAGE_2_HOST_BIT_KHR, VK_ACCESS_2_HOST_READ_BIT_KHR);
    const VkDependencyInfoKHR postCopyImageDependency =
        u::makeDependency(postCopyImageMemoryBarrier, postCopyImageImageBarrier);

    const Move<VkCommandPool> cmdPool =
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex);
    const Move<VkCommandBuffer> cmdBuffer =
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    AccelerationStructBufferProperties bufferProps;
    bufferProps.props.residency = m_params->resResidency;
    bufferProps.props.queue =
        m_params->resResidency != ResourceResidency::TRADITIONAL ? m_context.getSparseQueue() : VK_NULL_HANDLE;

    auto tlas = makeTopLevelAccelerationStructure();
    BlasPtr blas(makeBottomLevelAccelerationStructure().release());
    blas->setBuildType(m_params->build);
    blas->setGeometryData({{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}}, true, VK_GEOMETRY_OPAQUE_BIT_KHR);
    tlas->setBuildType(m_params->build);
    tlas->setInstanceCount(1);
    tlas->addInstance(blas, identityMatrix3x4, 0, (~0u), 0, VkGeometryInstanceFlagsKHR(0));
    beginCommandBuffer(vk, *cmdBuffer);
    blas->createAndBuild(vk, device, *cmdBuffer, allocator, bufferProps);
    tlas->createAndBuild(vk, device, *cmdBuffer, allocator, bufferProps);
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    const VkDescriptorImageInfo descriptorImageInfo =
        makeDescriptorImageInfo(VkSampler(), *view, VK_IMAGE_LAYOUT_GENERAL);
    const VkWriteDescriptorSetAccelerationStructureKHR writeDescriptorTlas{
        VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, //  VkStructureType sType;
        nullptr,                                                           //  const void* pNext;
        1,                                                                 //  uint32_t accelerationStructureCount;
        tlas->getPtr() //  const VkAccelerationStructureKHR* pAccelerationStructures;
    };

    DescriptorSetUpdateBuilder()
        .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                     VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &descriptorImageInfo)
        .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u),
                     VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, &writeDescriptorTlas)
        .update(vk, device);

    beginCommandBuffer(vk, *cmdBuffer);
    vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipeline);
    vk.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipelineLayout, 0, 1,
                             &descriptorSet.get(), 0, nullptr);
    vk.cmdPipelineBarrier2(*cmdBuffer, &preClearImageDependency);
    vk.cmdClearColorImage(*cmdBuffer, **image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearValue.color, 1,
                          &imageSubresourceRange);
    vk.cmdPipelineBarrier2(*cmdBuffer, &postClearImageDependency);
    cmdTraceRays(vk, *cmdBuffer,
                 &sourceRgenRegion, // rgen
                 &missRegion,       // miss
                 &chitRegion,       // hit
                 &callRegion,       // call
                 m_params->width, m_params->height, 1);
    vk.cmdPipelineBarrier2(*cmdBuffer, &postTraceRaysDependency);
    vk.cmdCopyImageToBuffer(*cmdBuffer, **image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, **referenceImageBuffer, 1u,
                            &bufferCopyImageRegion);
    vk.cmdPipelineBarrier2(*cmdBuffer, &postCopyImageDependency);
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    const VkBufferCopy bufferCopy{0, // VkDeviceSize srcOffset;
                                  0, // VkDeviceSize srcOffset;
                                  getBufferSizeForSBT(1, shaderGroupHandleSize, shaderGroupBaseAlignment)};
    const VkMemoryBarrier2KHR postCopySBTMemoryBarrier = makeMemoryBarrier2(
        VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
        VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_BINDING_TABLE_READ_BIT_KHR);
    const VkDependencyInfoKHR postClearImgCopySBTDependency =
        u::makeDependency(postCopySBTMemoryBarrier, postClearImageImageBarrier);

    beginCommandBuffer(vk, *cmdBuffer);
    vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipeline);
    vk.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipelineLayout, 0, 1,
                             &descriptorSet.get(), 0, nullptr);
    vk.cmdClearColorImage(*cmdBuffer, **image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearValue.color, 1,
                          &imageSubresourceRange);
    vk.cmdCopyBuffer(*cmdBuffer, **sourceRgenSbt, **copyRgenSbt, 1, &bufferCopy);
    vk.cmdPipelineBarrier2(*cmdBuffer, &postClearImgCopySBTDependency);
    cmdTraceRays(vk, *cmdBuffer,
                 &copyRgenRegion, // rgen
                 &missRegion,     // miss
                 &chitRegion,     // hit
                 &callRegion,     // call
                 m_params->width, m_params->height, 1);
    vk.cmdPipelineBarrier2(*cmdBuffer, &postTraceRaysDependency);
    vk.cmdCopyImageToBuffer(*cmdBuffer, **image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, **resultImageBuffer, 1u,
                            &bufferCopyImageRegion);
    vk.cmdPipelineBarrier2(*cmdBuffer, &postCopyImageDependency);
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    invalidateMappedMemoryRange(vk, device, referenceImageBuffer->getAllocation().getMemory(),
                                referenceImageBuffer->getAllocation().getOffset(), bufferSize);
    invalidateMappedMemoryRange(vk, device, resultImageBuffer->getAllocation().getMemory(),
                                resultImageBuffer->getAllocation().getOffset(), bufferSize);

    const void *referenceImageDataPtr = referenceImageBuffer->getAllocation().getHostPtr();
    const void *resultImageDataPtr    = resultImageBuffer->getAllocation().getHostPtr();

    return (std::memcmp(referenceImageDataPtr, resultImageDataPtr, bufferSize) == 0) ? TestStatus::pass("") :
                                                                                       TestStatus::fail("");
}

class ASUpdateCase : public RayTracingASBasicTestCase
{
public:
    ASUpdateCase(tcu::TestContext &context, const char *name, const TestParams &data);
    ~ASUpdateCase(void);

    TestInstance *createInstance(Context &context) const override;
};

class ASUpdateInstance : public RayTracingASBasicTestInstance
{
public:
    ASUpdateInstance(Context &context, const TestParams &data);
    ~ASUpdateInstance(void) = default;
    tcu::TestStatus iterate(void) override;

private:
    TestParams m_data;
};

ASUpdateCase::ASUpdateCase(tcu::TestContext &context, const char *name, const TestParams &data)
    : RayTracingASBasicTestCase(context, name, data)
{
}

ASUpdateCase::~ASUpdateCase(void)
{
}

TestInstance *ASUpdateCase::createInstance(Context &context) const
{
    return new ASUpdateInstance(context, m_data);
}

ASUpdateInstance::ASUpdateInstance(Context &context, const TestParams &data)
    : RayTracingASBasicTestInstance(context, data)
    , m_data(data)
{
}

TestStatus ASUpdateInstance::iterate(void)
{
    const InstanceInterface &vki            = m_context.getInstanceInterface();
    const DeviceInterface &vkd              = m_context.getDeviceInterface();
    const VkDevice device                   = m_context.getDevice();
    const VkPhysicalDevice physicalDevice   = m_context.getPhysicalDevice();
    const uint32_t queueFamilyIndex         = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue                     = m_context.getUniversalQueue();
    Allocator &allocator                    = m_context.getDefaultAllocator();
    const uint32_t pixelCount               = m_data.width * m_data.height;
    const uint32_t shaderGroupHandleSize    = getShaderGroupSize(vki, physicalDevice);
    const uint32_t shaderGroupBaseAlignment = getShaderGroupBaseAlignment(vki, physicalDevice);

    const Move<VkDescriptorSetLayout> descriptorSetLayout =
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, ALL_RAY_TRACING_STAGES)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, ALL_RAY_TRACING_STAGES)
            .build(vkd, device);
    const Move<VkDescriptorPool> descriptorPool =
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
            .addType(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
            .build(vkd, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
    const Move<VkDescriptorSet> descriptorSet   = makeDescriptorSet(vkd, device, *descriptorPool, *descriptorSetLayout);
    const Move<VkPipelineLayout> pipelineLayout = makePipelineLayout(vkd, device, descriptorSetLayout.get());

    de::MovePtr<RayTracingPipeline> rayTracingPipeline = de::newMovePtr<RayTracingPipeline>();
    m_data.testConfiguration->initRayTracingShaders(rayTracingPipeline, m_context, m_data);
    Move<VkPipeline> pipeline = rayTracingPipeline->createPipeline(vkd, device, *pipelineLayout);

    de::MovePtr<BufferWithMemory> raygenShaderBindingTable;
    de::MovePtr<BufferWithMemory> hitShaderBindingTable;
    de::MovePtr<BufferWithMemory> missShaderBindingTable;
    m_data.testConfiguration->initShaderBindingTables(
        rayTracingPipeline, m_context, m_data, *pipeline, shaderGroupHandleSize, shaderGroupBaseAlignment,
        raygenShaderBindingTable, hitShaderBindingTable, missShaderBindingTable);

    const VkStridedDeviceAddressRegionKHR raygenShaderBindingTableRegion =
        makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, raygenShaderBindingTable->get(), 0),
                                          shaderGroupHandleSize, shaderGroupHandleSize);
    const VkStridedDeviceAddressRegionKHR missShaderBindingTableRegion =
        makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, missShaderBindingTable->get(), 0),
                                          shaderGroupHandleSize, shaderGroupHandleSize);
    const VkStridedDeviceAddressRegionKHR hitShaderBindingTableRegion =
        makeStridedDeviceAddressRegionKHR(getBufferDeviceAddress(vkd, device, hitShaderBindingTable->get(), 0),
                                          shaderGroupHandleSize, shaderGroupHandleSize);
    const VkStridedDeviceAddressRegionKHR callableShaderBindingTableRegion = makeStridedDeviceAddressRegionKHR(0, 0, 0);

    const VkFormat imageFormat              = m_data.testConfiguration->getResultImageFormat();
    const VkImageCreateInfo imageCreateInfo = makeImageCreateInfo(m_data.width, m_data.height, imageFormat);
    const VkImageSubresourceRange imageSubresourceRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0, 1u);
    const de::MovePtr<ImageWithMemory> image = de::MovePtr<ImageWithMemory>(
        new ImageWithMemory(vkd, device, allocator, imageCreateInfo, MemoryRequirement::Any));
    const Move<VkImageView> imageView =
        makeImageView(vkd, device, **image, VK_IMAGE_VIEW_TYPE_2D, imageFormat, imageSubresourceRange);

    const VkBufferCreateInfo resultBufferCreateInfo = makeBufferCreateInfo(
        pixelCount * m_data.testConfiguration->getResultImageFormatSize(), VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    const VkImageSubresourceLayers resultBufferImageSubresourceLayers =
        makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u);
    const VkBufferImageCopy resultBufferImageRegion =
        makeBufferImageCopy(makeExtent3D(m_data.width, m_data.height, 1u), resultBufferImageSubresourceLayers);
    de::MovePtr<BufferWithMemory> resultBuffer = de::MovePtr<BufferWithMemory>(
        new BufferWithMemory(vkd, device, allocator, resultBufferCreateInfo, MemoryRequirement::HostVisible));

    const VkDescriptorImageInfo descriptorImageInfo =
        makeDescriptorImageInfo(VK_NULL_HANDLE, *imageView, VK_IMAGE_LAYOUT_GENERAL);

    const Move<VkCommandPool> cmdPool = createCommandPool(vkd, device, 0, queueFamilyIndex);
    const Move<VkCommandBuffer> cmdBuffer =
        allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> bottomLevelAccelerationStructures;
    de::MovePtr<TopLevelAccelerationStructure> topLevelAccelerationStructure;
    std::vector<de::SharedPtr<BottomLevelAccelerationStructure>> bottomLevelAccelerationStructureCopies;
    de::MovePtr<TopLevelAccelerationStructure> topLevelAccelerationStructureCopy;
    std::vector<de::SharedPtr<SerialStorage>> bottomSerialized;
    std::vector<de::SharedPtr<SerialStorage>> topSerialized;
    std::vector<VkDeviceSize> accelerationCompactedSizes;
    std::vector<VkDeviceSize> accelerationSerialSizes;
    Move<VkQueryPool> m_queryPoolCompact;
    Move<VkQueryPool> m_queryPoolSerial;

    beginCommandBuffer(vkd, *cmdBuffer, 0u);
    {
        const VkImageMemoryBarrier preImageBarrier =
            makeImageMemoryBarrier(0u, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, **image, imageSubresourceRange);
        cmdPipelineImageMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                      VK_PIPELINE_STAGE_TRANSFER_BIT, &preImageBarrier);
        const VkClearValue clearValue = m_data.testConfiguration->getClearValue();
        vkd.cmdClearColorImage(*cmdBuffer, **image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearValue.color, 1,
                               &imageSubresourceRange);
        const VkImageMemoryBarrier postImageBarrier = makeImageMemoryBarrier(
            VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, **image, imageSubresourceRange);
        cmdPipelineImageMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                      VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, &postImageBarrier);

        // build bottom level acceleration structures and their copies ( only when we are testing copying bottom level acceleration structures )
        bool bottomCompact = m_data.operationType == OP_COMPACT && m_data.operationTarget == OT_BOTTOM_ACCELERATION;
        const bool buildWithoutGeom   = (m_data.emptyASCase == EmptyAccelerationStructureCase::NO_GEOMETRIES_BOTTOM);
        const bool bottomNoPrimitives = (m_data.emptyASCase == EmptyAccelerationStructureCase::NO_PRIMITIVES_BOTTOM);
        const bool topNoPrimitives    = (m_data.emptyASCase == EmptyAccelerationStructureCase::NO_PRIMITIVES_TOP);
        const bool inactiveInstances  = (m_data.emptyASCase == EmptyAccelerationStructureCase::INACTIVE_INSTANCES);
        bottomLevelAccelerationStructures =
            m_data.testConfiguration->initBottomAccelerationStructures(m_context, m_data);
        VkBuildAccelerationStructureFlagsKHR allowCompactionFlag =
            VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
        VkBuildAccelerationStructureFlagsKHR emptyCompactionFlag = VkBuildAccelerationStructureFlagsKHR(0);
        VkBuildAccelerationStructureFlagsKHR bottomCompactFlags =
            (bottomCompact ? allowCompactionFlag : emptyCompactionFlag);
        VkBuildAccelerationStructureFlagsKHR bottomBuildFlags = m_data.buildFlags | bottomCompactFlags;
        std::vector<VkAccelerationStructureKHR> accelerationStructureHandles;
        std::vector<VkDeviceSize> bottomBlasCompactSize;
        std::vector<VkDeviceSize> bottomBlasSerialSize;

        AccelerationStructBufferProperties bufferProps;
        bufferProps.props.residency = m_data.resResidency;
        bufferProps.props.queue =
            m_data.resResidency != ResourceResidency::TRADITIONAL ? m_context.getSparseQueue() : VK_NULL_HANDLE;

        for (auto &blas : bottomLevelAccelerationStructures)
        {
            blas->setBuildType(m_data.buildType);
            blas->setBuildFlags(bottomBuildFlags);
            blas->setUseArrayOfPointers(m_data.bottomUsesAOP);
            blas->setCreateGeneric(m_data.bottomGeneric);
            blas->setCreationBufferUnbounded(m_data.bottomUnboundedCreation);
            blas->setBuildWithoutGeometries(buildWithoutGeom);
            blas->setBuildWithoutPrimitives(bottomNoPrimitives);
            blas->createAndBuild(vkd, device, *cmdBuffer, allocator, bufferProps);
            accelerationStructureHandles.push_back(*(blas->getPtr()));
        }

        auto bottomLevelAccelerationStructuresPtr = &bottomLevelAccelerationStructures;
        // build top level acceleration structures and their copies ( only when we are testing copying top level acceleration structures )
        bool topCompact = m_data.operationType == OP_COMPACT && m_data.operationTarget == OT_TOP_ACCELERATION;
        VkBuildAccelerationStructureFlagsKHR topCompactFlags = (topCompact ? allowCompactionFlag : emptyCompactionFlag);
        VkBuildAccelerationStructureFlagsKHR topBuildFlags   = m_data.buildFlags | topCompactFlags;
        std::vector<VkAccelerationStructureKHR> topLevelStructureHandles;
        std::vector<VkDeviceSize> topBlasCompactSize;
        std::vector<VkDeviceSize> topBlasSerialSize;

        topLevelAccelerationStructure = m_data.testConfiguration->initTopAccelerationStructure(
            m_context, m_data, *bottomLevelAccelerationStructuresPtr);
        topLevelAccelerationStructure->setBuildType(m_data.buildType);
        topLevelAccelerationStructure->setBuildFlags(topBuildFlags);
        topLevelAccelerationStructure->setBuildWithoutPrimitives(topNoPrimitives);
        topLevelAccelerationStructure->setUseArrayOfPointers(m_data.topUsesAOP);
        topLevelAccelerationStructure->setCreateGeneric(m_data.topGeneric);
        topLevelAccelerationStructure->setCreationBufferUnbounded(m_data.topUnboundedCreation);
        topLevelAccelerationStructure->setInactiveInstances(inactiveInstances);
        topLevelAccelerationStructure->createAndBuild(vkd, device, *cmdBuffer, allocator, bufferProps);
        topLevelStructureHandles.push_back(*(topLevelAccelerationStructure->getPtr()));

        const VkMemoryBarrier postBuildBarrier = makeMemoryBarrier(VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                                                                   VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
        cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                                 VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, &postBuildBarrier);

        auto config = static_cast<UpdateableASConfiguration *>(m_data.testConfiguration.get());
        const std::vector<tcu::Vec3> vertices = config->vertices;
        const std::vector<uint32_t> indices   = config->indices;

        if (m_data.updateCase == UpdateCase::VERTICES)
        {
            for (auto &blas : bottomLevelAccelerationStructures)
            {
                const std::vector<tcu::Vec3> verticesUpdate = {
                    tcu::Vec3(0.0f, 0.0f, -0.5f),  tcu::Vec3(0.5f, 0.0f, -0.5f),  tcu::Vec3(0.0f, 0.5f, -0.5f),
                    tcu::Vec3(0.0f, 0.0f, -0.5f),  tcu::Vec3(0.5f, 0.0f, -0.5f),  tcu::Vec3(0.0f, 0.5f, -0.5f),
                    tcu::Vec3(-0.8f, 0.8f, -0.5f), tcu::Vec3(-0.3f, 0.8f, -0.5f), tcu::Vec3(-0.8f, 0.3f, -0.5f),
                    tcu::Vec3(-0.8f, 0.8f, -0.5f), tcu::Vec3(-0.3f, 0.8f, -0.5f), tcu::Vec3(-0.8f, 0.3f, -0.5f),
                };

                de::SharedPtr<RaytracedGeometryBase> geometry;
                geometry = makeRaytracedGeometry(VK_GEOMETRY_TYPE_TRIANGLES_KHR, m_data.vertexFormat, m_data.indexType);

                for (auto it = begin(verticesUpdate), eit = end(verticesUpdate); it != eit; ++it)
                    geometry->addVertex(*it);

                if (m_data.indexType != VK_INDEX_TYPE_NONE_KHR)
                {
                    for (auto it = begin(indices), eit = end(indices); it != eit; ++it)
                        geometry->addIndex(*it);
                }
                blas->updateGeometry(0, geometry);
                blas->build(vkd, device, *cmdBuffer, blas.get());
            }
        }
        else if (m_data.updateCase == UpdateCase::INDICES)
        {
            for (auto &blas : bottomLevelAccelerationStructures)
            {
                const std::vector<uint32_t> indicesUpdate = {
                    3, 4, 5, 3, 10, 9,
                };

                de::SharedPtr<RaytracedGeometryBase> geometry;
                geometry = makeRaytracedGeometry(VK_GEOMETRY_TYPE_TRIANGLES_KHR, m_data.vertexFormat, m_data.indexType);

                for (auto it = begin(vertices), eit = end(vertices); it != eit; ++it)
                    geometry->addVertex(*it);

                if (m_data.indexType != VK_INDEX_TYPE_NONE_KHR)
                {
                    for (auto it = begin(indicesUpdate), eit = end(indicesUpdate); it != eit; ++it)
                        geometry->addIndex(*it);
                }
                blas->updateGeometry(0, geometry);
                blas->build(vkd, device, *cmdBuffer, blas.get());
            }
        }
        else if (m_data.updateCase == UpdateCase::TRANSFORM)
        {
            const VkTransformMatrixKHR translatedMatrix = {
                {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, -0.5f}}};
            topLevelAccelerationStructure->updateInstanceMatrix(vkd, device, 0, translatedMatrix);
            topLevelAccelerationStructure->build(vkd, device, *cmdBuffer, topLevelAccelerationStructure.get());
        }
        else if (m_data.updateCase == UpdateCase::GEOMETRY_TRANSFORM)
        {
            const VkTransformMatrixKHR translatedMatrix = {
                {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, -0.5f}}};

            for (auto &blas : bottomLevelAccelerationStructures)
            {
                blas->setGeometryTransform(0u, translatedMatrix);
                blas->build(vkd, device, *cmdBuffer, blas.get());
            }
        }
        else if (m_data.updateCase == UpdateCase::DEGENERATE)
        {
            for (auto &blas : bottomLevelAccelerationStructures)
            {
                // After update make first triangle degenerate
                std::vector<tcu::Vec3> modifiedVertices = vertices;
                tcu::Vec3 centerPoint = (config->vertices[0] + config->vertices[1] + config->vertices[2]) / 3.0f;
                modifiedVertices[0]   = centerPoint;
                modifiedVertices[1]   = centerPoint;
                modifiedVertices[2]   = centerPoint;
                // Restore second triangle
                modifiedVertices[3] = config->vertices[3];
                modifiedVertices[4] = config->vertices[4];
                modifiedVertices[5] = config->vertices[5];

                const std::vector<uint32_t> indicesUpdate = {
                    0, 1, 2, 3, 4, 5,
                };

                de::SharedPtr<RaytracedGeometryBase> geometry;
                geometry = makeRaytracedGeometry(VK_GEOMETRY_TYPE_TRIANGLES_KHR, m_data.vertexFormat, m_data.indexType);

                for (auto it = begin(modifiedVertices), eit = end(modifiedVertices); it != eit; ++it)
                    geometry->addVertex(*it);

                if (m_data.indexType != VK_INDEX_TYPE_NONE_KHR)
                {
                    for (auto it = begin(indicesUpdate), eit = end(indicesUpdate); it != eit; ++it)
                        geometry->addIndex(*it);
                }
                blas->updateGeometry(0, geometry);
                blas->build(vkd, device, *cmdBuffer, blas.get());
            }
        }

        const TopLevelAccelerationStructure *topLevelRayTracedPtr = topLevelAccelerationStructure.get();
        const VkMemoryBarrier preTraceMemoryBarrier =
            makeMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                              VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        cmdPipelineMemoryBarrier(
            vkd, *cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
            VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, &preTraceMemoryBarrier);

        VkWriteDescriptorSetAccelerationStructureKHR accelerationStructureWriteDescriptorSet = {
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, //  VkStructureType sType;
            nullptr,                                                           //  const void* pNext;
            1u,                                                                //  uint32_t accelerationStructureCount;
            topLevelRayTracedPtr->getPtr(), //  const VkAccelerationStructureKHR* pAccelerationStructures;
        };

        DescriptorSetUpdateBuilder()
            .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                         VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &descriptorImageInfo)
            .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u),
                         VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, &accelerationStructureWriteDescriptorSet)
            .update(vkd, device);

        vkd.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipelineLayout, 0, 1,
                                  &descriptorSet.get(), 0, nullptr);

        vkd.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipeline);

        cmdTraceRays(vkd, *cmdBuffer, &raygenShaderBindingTableRegion, &missShaderBindingTableRegion,
                     &hitShaderBindingTableRegion, &callableShaderBindingTableRegion, m_data.width, m_data.height, 1);

        const VkMemoryBarrier postTraceMemoryBarrier =
            makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        const VkMemoryBarrier postCopyMemoryBarrier =
            makeMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
        cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, &postTraceMemoryBarrier);

        vkd.cmdCopyImageToBuffer(*cmdBuffer, **image, VK_IMAGE_LAYOUT_GENERAL, **resultBuffer, 1u,
                                 &resultBufferImageRegion);

        cmdPipelineMemoryBarrier(vkd, *cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                                 &postCopyMemoryBarrier);
    }
    endCommandBuffer(vkd, *cmdBuffer);

    submitCommandsAndWait(vkd, device, queue, cmdBuffer.get());

    invalidateMappedMemoryRange(vkd, device, resultBuffer->getAllocation().getMemory(),
                                resultBuffer->getAllocation().getOffset(), pixelCount * sizeof(uint32_t));

    bool result = m_data.testConfiguration->verifyImage(resultBuffer.get(), m_context, m_data);

    if (result)
        return tcu::TestStatus::pass("Pass");
    else
        return tcu::TestStatus::fail("Fail");
}

// TEST MECHANISM:
//
// These tests update a bottom-level acceleration structure using a source structure that is different from the
// destination one, and check the destination does not depend on its previous contents or on the source structure after
// the update. Implementations with a short traversal stack fall back on data stored in the structure, like parent
// links, when the stack overflows, so the geometry and shaders try to make traversal go through the whole structure:
// rays count every candidate intersection without accepting any of them, and the axis-aligned bounding box of every
// triangle contains every ray. Node bounding boxes enclosing whole triangles contain every ray too, but implementations
// may build tighter nodes, for example using spatial splits or oriented bounding boxes.
//
// - Build the source structure with ALLOW_UPDATE.
// - Create the destination structure, filling its memory with garbage, and update it from the source structure using
//   the same or moved vertices.
// - Trace a grid of rays along -Z against both structures. For each candidate:
//       count += 1; primitiveSum += primitiveIndex; closestT = min(closestT, t);
// - Trash the source structure memory and trace against the destination structure again.
// - Compare every result with values computed on the host from the geometry layout.
//
// The geometry is made of many layers at different depths, with two triangles per layer. Each ray handling a candidate
// for every triangle would be too slow on some implementations, so most layers do not cover the whole grid:
//
// - One in every kFullLayerStride layers is a full quad, and every ray goes through one of its triangles.
// - The rest hold two slivers: thin triangles crossing the whole ray grid diagonally, with axis-aligned bounding boxes
//   containing every ray, but which contain the origin of a single target ray. Slivers take turns targeting rays, so
//   each ray hits a similar number of them. For example, slivers 0, 1 and 2 target rays 0, 97 and 194, which are rays
//   (0, 0), (1, 6) and (2, 12) in the grid.
//
// With 4096 layers and 128 full quads, each ray handles 128 full quad candidates and 31 sliver candidates.
//
// Moving vertices reverses the layer depth order, shifts the diagonal splitting each full quad and changes the target
// ray of every sliver, so results only match the expected values when the update uses the new vertices.
//
// Variants:
// - Host or device builds.
// - No build preference, prefer fast trace or prefer fast build.
// - Same or moved vertices.
// - Non-indexed or indexed geometry.
namespace UpdateCopy
{

struct Params
{
    VkAccelerationStructureBuildTypeKHR buildType;
    VkBuildAccelerationStructureFlagsKHR buildFlags; // Added to VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR.
    VkIndexType indexType;
    bool moveVertices; // Move vertices when updating the structure, or keep them in place.
};

using ParamsPtr = std::shared_ptr<const Params>;

// See the test mechanism comment above for the geometry layout.
constexpr uint32_t kLayerCount      = 4096u;
constexpr uint32_t kFullLayerStride = 32u; // One in every kFullLayerStride layers is a full quad.
constexpr uint32_t kExtent          = 16u; // Rays are launched in a grid with this width and height.
constexpr uint32_t kRayCount        = kExtent * kExtent;
constexpr float kQuadSize           = 2.0f;
constexpr float kRayOriginZ         = 1.0f;
constexpr uint8_t kTrashValue       = 0xAAu;

// Sliver number s targets ray (s * kTargetStride + offset) % kRayCount, where the offset is zero for the source
// geometry and kMovedTargetOffset for moved vertices. The stride is odd, so each run of kRayCount consecutive slivers
// targets every ray once, and slivers in the same layer target rays that are far from each other.
constexpr uint32_t kTargetStride      = 97u;
constexpr uint32_t kMovedTargetOffset = kRayCount / 2u;

// Slivers go through the origin of their target ray along a line with slope kSliverSlope or -kSliverSlope, which is
// kExtent / (kExtent - 1). With this slope, the vertical distance from the line to the origin of any other ray is at
// least 1 / (kExtent - 1) pixels: for a ray at an offset of (dx, dy) pixels from the target, it is
// |(kExtent - 1) * dy -/+ kExtent * dx| / (kExtent - 1) pixels, which can only be zero if dy is a multiple of kExtent.
// Slivers extend kSliverHalfHeight vertically on each side of the line, so the target ray origin is well inside them
// and the other ray origins are well outside. Slivers extend kSliverHalfLength horizontally on each side of the target,
// so their bounding boxes contain every ray origin.
constexpr float kSliverSlope      = static_cast<float>(kExtent) / static_cast<float>(kExtent - 1u);
constexpr float kSliverHalfHeight = 1.0f / 32.0f / static_cast<float>(kExtent); // 1/32 of a pixel.
constexpr float kSliverHalfLength = 1.5f;
static_assert(kSliverHalfHeight * static_cast<float>(kExtent) < 0.5f / static_cast<float>(kExtent - 1u),
              "Slivers must stay far from the origins of rays other than their target");

bool isFullLayer(uint32_t layer)
{
    return (layer % kFullLayerStride == 0u);
}

// Layer depths are in the (-1, 0) range.
float getLayerDepth(uint32_t layer, bool moved)
{
    // Each layer is farther away than the previous one.
    const float depth = -static_cast<float>(layer + 1u) / static_cast<float>(kLayerCount + 1u);

    // Moving vertices reverses the layer order, so the closest layer becomes the farthest one and vice versa.
    return (moved ? -1.0f - depth : depth);
}

// Full quads extend beyond the ray grid in every direction. The diagonal splitting each quad in two triangles is offset
// by a fraction of a pixel so it never crosses the center of a pixel, where rays are launched. Moving vertices
// displaces the diagonal to the right while keeping the ray grid covered, so rays close to the diagonal go through a
// different triangle.
tcu::Vec2 getQuadMin(bool moved)
{
    const float offset = 0.125f / static_cast<float>(kExtent);
    return tcu::Vec2(-0.5f + offset + (moved ? 0.25f : 0.0f), -0.5f + offset);
}

tcu::Vec2 getRayOrigin(uint32_t x, uint32_t y)
{
    return tcu::Vec2((static_cast<float>(x) + 0.5f) / static_cast<float>(kExtent),
                     (static_cast<float>(y) + 0.5f) / static_cast<float>(kExtent));
}

tcu::Vec2 getRayOrigin(uint32_t rayIndex)
{
    return getRayOrigin(rayIndex % kExtent, rayIndex / kExtent);
}

std::array<tcu::Vec3, 3> getSliverVertices(uint32_t targetRay, bool positiveSlope, float z)
{
    const auto target = getRayOrigin(targetRay);
    const float slope = (positiveSlope ? kSliverSlope : -kSliverSlope);
    const float dy    = slope * kSliverHalfLength;

    // The first two vertices are below the line at both ends, and the third one is above the line at the target.
    return {{
        tcu::Vec3(target.x() - kSliverHalfLength, target.y() - dy - kSliverHalfHeight, z),
        tcu::Vec3(target.x() + kSliverHalfLength, target.y() + dy - kSliverHalfHeight, z),
        tcu::Vec3(target.x(), target.y() + kSliverHalfHeight, z),
    }};
}

// Each layer has two triangles, with primitive indices 2 * layer and 2 * layer + 1. Layer types and indices do not
// depend on the moved flag, as updates must not change them.
struct Layer
{
    float depth;
    bool full;
    std::array<tcu::Vec3, 6> vertices; // 4 vertices in full quads and 6 in sliver layers.
    uint32_t vertexCount;
    std::array<uint32_t, 6> indices;    // Two triangles, indexing the vertices above.
    std::array<uint32_t, 2> targetRays; // Ray hit by each triangle in sliver layers.
};

std::vector<Layer> makeLayers(bool moved)
{
    const auto quadMin          = getQuadMin(moved);
    const auto quadMax          = quadMin + tcu::Vec2(kQuadSize);
    const uint32_t targetOffset = (moved ? kMovedTargetOffset : 0u);
    uint32_t sliverCount        = 0u;
    std::vector<Layer> layers(kLayerCount);

    for (uint32_t layerIndex = 0u; layerIndex < kLayerCount; ++layerIndex)
    {
        auto &layer   = layers.at(layerIndex);
        const float z = getLayerDepth(layerIndex, moved);

        layer.depth      = z;
        layer.full       = isFullLayer(layerIndex);
        layer.targetRays = {0u, 0u};

        if (layer.full)
        {
            // The first triangle covers the area below the v1-v2 diagonal and the second one the area above it.
            layer.vertices.at(0) = tcu::Vec3(quadMin.x(), quadMin.y(), z);
            layer.vertices.at(1) = tcu::Vec3(quadMax.x(), quadMin.y(), z);
            layer.vertices.at(2) = tcu::Vec3(quadMin.x(), quadMax.y(), z);
            layer.vertices.at(3) = tcu::Vec3(quadMax.x(), quadMax.y(), z);
            layer.vertexCount    = 4u;
            layer.indices        = {0u, 1u, 2u, 1u, 3u, 2u};
        }
        else
        {
            // The two slivers have opposite slopes.
            for (uint32_t triangle = 0u; triangle < 2u; ++triangle)
            {
                const uint32_t targetRay = (sliverCount * kTargetStride + targetOffset) % kRayCount;
                const auto sliver        = getSliverVertices(targetRay, (triangle == 0u), z);

                std::copy(sliver.begin(), sliver.end(), layer.vertices.begin() + 3u * triangle);
                layer.targetRays.at(triangle) = targetRay;
                ++sliverCount;
            }
            layer.vertexCount = 6u;
            layer.indices     = {0u, 1u, 2u, 3u, 4u, 5u};
        }
    }

    return layers;
}

de::SharedPtr<RaytracedGeometryBase> makeGeometry(VkIndexType indexType, bool moved)
{
    const auto geometry = makeRaytracedGeometry(VK_GEOMETRY_TYPE_TRIANGLES_KHR, VK_FORMAT_R32G32B32_SFLOAT, indexType);

    for (const auto &layer : makeLayers(moved))
    {
        if (indexType == VK_INDEX_TYPE_NONE_KHR)
        {
            for (const auto index : layer.indices)
                geometry->addVertex(layer.vertices.at(index));
        }
        else
        {
            const uint32_t firstVertex = static_cast<uint32_t>(geometry->getVertexCount());

            for (uint32_t i = 0u; i < layer.vertexCount; ++i)
                geometry->addVertex(layer.vertices.at(i));

            for (const auto index : layer.indices)
                geometry->addIndex(firstVertex + index);
        }
    }

    // Not opaque, so shaders see every candidate intersection, and only once.
    geometry->setGeometryFlags(VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR);
    return geometry;
}

struct ExpectedResult
{
    uint32_t count        = 0u;
    uint32_t primitiveSum = 0u;
    float closestDepth    = -std::numeric_limits<float>::infinity();
};

std::vector<ExpectedResult> getExpectedResults(bool moved)
{
    const auto quadMin = getQuadMin(moved);
    const auto layers  = makeLayers(moved);
    std::vector<ExpectedResult> expected(kRayCount);

    const auto addCandidate = [&expected](uint32_t rayIndex, uint32_t primitiveIndex, float depth)
    {
        auto &result = expected.at(rayIndex);
        ++result.count;
        result.primitiveSum += primitiveIndex;
        result.closestDepth = std::max(result.closestDepth, depth);
    };

    for (uint32_t layerIndex = 0u; layerIndex < kLayerCount; ++layerIndex)
    {
        const auto &layer = layers.at(layerIndex);

        if (layer.full)
        {
            // Each ray goes through the first or second triangle depending on the side of the diagonal.
            for (uint32_t rayIndex = 0u; rayIndex < kRayCount; ++rayIndex)
            {
                const auto rayOrigin     = getRayOrigin(rayIndex);
                const bool aboveDiagonal = ((rayOrigin.x() - quadMin.x()) + (rayOrigin.y() - quadMin.y()) > kQuadSize);
                const uint32_t triangle  = (aboveDiagonal ? 1u : 0u);

                addCandidate(rayIndex, 2u * layerIndex + triangle, layer.depth);
            }
        }
        else
        {
            for (uint32_t triangle = 0u; triangle < 2u; ++triangle)
                addCandidate(layer.targetRays.at(triangle), 2u * layerIndex + triangle, layer.depth);
        }
    }

    return expected;
}

// Each result is (candidate count, sum of candidate primitive indices, closest candidate T as uint bits, unused).
// T is stored as uint bits because it is updated with atomicMin in the any-hit shader, and integer atomics do not need
// extra features. Positive float values have the same order as their bit patterns interpreted as uints, so the minimum
// is preserved. The ray query variant does not need atomics but uses the same results for consistency.
void verifyResults(tcu::TestLog &log, const tcu::UVec4 *results, const std::vector<ExpectedResult> &expected,
                   const std::string &resultsName)
{
    const float tThreshold   = 0.25f / static_cast<float>(kLayerCount); // Fraction of the layer separation.
    const uint32_t maxLogged = 10u;
    uint32_t errorCount      = 0u;

    for (uint32_t y = 0u; y < kExtent; ++y)
        for (uint32_t x = 0u; x < kExtent; ++x)
        {
            const uint32_t rayIndex = y * kExtent + x;
            const auto &exp         = expected.at(rayIndex);
            const float expectedT   = kRayOriginZ - exp.closestDepth;
            const auto &result      = results[rayIndex];
            const float resultT     = tcu::Float32(result.z()).asFloat();

            if (result.x() != exp.count || result.y() != exp.primitiveSum ||
                !(std::abs(resultT - expectedT) <= tThreshold))
            {
                if (errorCount < maxLogged)
                {
                    log << tcu::TestLog::Message << resultsName << ": unexpected result at (" << x << ", " << y
                        << "): count=" << result.x() << " primitiveSum=" << result.y() << " closestT=" << resultT
                        << "; expected count=" << exp.count << " primitiveSum=" << exp.primitiveSum
                        << " closestT=" << expectedT << tcu::TestLog::EndMessage;
                }
                ++errorCount;
            }
        }

    if (errorCount > 0u)
        TCU_FAIL(resultsName + ": unexpected results for " + std::to_string(errorCount) + " rays");
}

class Instance : public TestInstance
{
public:
    Instance(Context &context, ParamsPtr params) : TestInstance(context), m_params(params)
    {
    }
    TestStatus iterate(void) override;

protected:
    const ParamsPtr m_params;
};

class Case : public TestCase
{
public:
    Case(TestContext &testCtx, const std::string &name, ParamsPtr params) : TestCase(testCtx, name), m_params(params)
    {
    }
    void checkSupport(Context &context) const override;
    void initPrograms(SourceCollections &programs) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new Instance(context, m_params);
    }

protected:
    const ParamsPtr m_params;
};

void Case::checkSupport(Context &context) const
{
    commonASTestsCheckSupport(context);

    if (m_params->buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR &&
        !context.getAccelerationStructureFeatures().accelerationStructureHostCommands)
        TCU_THROW(NotSupportedError,
                  "Requires VkPhysicalDeviceAccelerationStructureFeaturesKHR::accelerationStructureHostCommands");
}

void Case::initPrograms(SourceCollections &programs) const
{
    const ShaderBuildOptions buildOptions(programs.usedVulkanVersion, SPIRV_VERSION_1_4, 0u, true);

    std::ostringstream rgen;
    rgen << "#version 460 core\n"
         << "#extension GL_EXT_ray_tracing : require\n"
         << "layout(location = 0) rayPayloadEXT uvec4 payload;\n"
         << "layout(set = 0, binding = 1) uniform accelerationStructureEXT topLevelAS;\n"
         << "void main()\n"
         << "{\n"
         << "    const float rx        = (float(gl_LaunchIDEXT.x) + 0.5) / float(gl_LaunchSizeEXT.x);\n"
         << "    const float ry        = (float(gl_LaunchIDEXT.y) + 0.5) / float(gl_LaunchSizeEXT.y);\n"
         << "    const vec3  origin    = vec3(rx, ry, " << kRayOriginZ << ");\n"
         << "    const vec3  direction = vec3(0.0, 0.0, -1.0);\n"
         << "    traceRayEXT(topLevelAS, gl_RayFlagsNoneEXT, 0xFFu, 0u, 0u, 0u, origin, 0.0, direction, 3.0, 0);\n"
         << "}\n";
    programs.glslSources.add("rgen") << glu::RaygenSource(rgen.str()) << buildOptions;

    // Every candidate is ignored after recording it, so the closest-hit shader is never invoked. Results are
    // initialized from the host. Positive float values have the same order as their bit patterns interpreted as uints.
    std::ostringstream ahit;
    ahit << "#version 460 core\n"
         << "#extension GL_EXT_ray_tracing : require\n"
         << "layout(location = 0) rayPayloadInEXT uvec4 payload;\n"
         << "layout(set = 0, binding = 0, std430) buffer OutputBlock { uvec4 results[]; } outputBuffer;\n"
         << "void main()\n"
         << "{\n"
         << "    const uint index = gl_LaunchIDEXT.y * gl_LaunchSizeEXT.x + gl_LaunchIDEXT.x;\n"
         << "    atomicAdd(outputBuffer.results[index].x, 1u);\n"
         << "    atomicAdd(outputBuffer.results[index].y, uint(gl_PrimitiveID));\n"
         << "    atomicMin(outputBuffer.results[index].z, floatBitsToUint(gl_HitTEXT));\n"
         << "    ignoreIntersectionEXT;\n"
         << "}\n";
    programs.glslSources.add("ahit") << glu::AnyHitSource(ahit.str()) << buildOptions;

    std::ostringstream miss;
    miss << "#version 460 core\n"
         << "#extension GL_EXT_ray_tracing : require\n"
         << "layout(location = 0) rayPayloadInEXT uvec4 payload;\n"
         << "void main()\n"
         << "{\n"
         << "}\n";
    programs.glslSources.add("miss") << glu::MissSource(miss.str()) << buildOptions;
}

TestStatus Instance::iterate(void)
{
    const auto ctx             = m_context.getContextCommonData();
    const auto &binaries       = m_context.getBinaryCollection();
    const auto rtProps         = makeRayTracingProperties(ctx.vki, ctx.physicalDevice);
    const auto sgHandleSize    = rtProps->getShaderGroupHandleSize();
    const auto sgBaseAlignment = rtProps->getShaderGroupBaseAlignment();

    // Rays are traced against the source structure, against the destination structure, and against the destination
    // structure again after trashing the source structure memory.
    constexpr uint32_t kSrcResults           = 0u;
    constexpr uint32_t kDstResults           = 1u;
    constexpr uint32_t kDstAfterTrashResults = 2u;
    constexpr uint32_t kResultsCount         = 3u;

    const auto resultBufferSize = static_cast<VkDeviceSize>(kExtent * kExtent * sizeof(tcu::UVec4));
    const auto resultBufferInfo = makeBufferCreateInfo(resultBufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    const tcu::UVec4 initialResult(0u, 0u, tcu::Float32::inf(1).bits(), 0u);
    std::vector<std::unique_ptr<BufferWithMemory>> resultBuffers;
    for (uint32_t i = 0u; i < kResultsCount; ++i)
    {
        resultBuffers.emplace_back(
            new BufferWithMemory(ctx.vkd, ctx.device, ctx.allocator, resultBufferInfo, HostIntent::RW));
        auto &alloc = resultBuffers.back()->getAllocation();
        std::fill_n(reinterpret_cast<tcu::UVec4 *>(alloc.getHostPtr()), kExtent * kExtent, initialResult);
        flushAlloc(ctx.vkd, ctx.device, alloc);
    }

    const auto setLayout =
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_ANY_HIT_BIT_KHR)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_SHADER_STAGE_RAYGEN_BIT_KHR)
            .build(ctx.vkd, ctx.device);
    const auto descriptorPool =
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kResultsCount)
            .addType(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, kResultsCount)
            .build(ctx.vkd, ctx.device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, kResultsCount);
    std::vector<Move<VkDescriptorSet>> descriptorSets;
    for (uint32_t i = 0u; i < kResultsCount; ++i)
        descriptorSets.push_back(makeDescriptorSet(ctx.vkd, ctx.device, *descriptorPool, *setLayout));
    const auto pipelineLayout = makePipelineLayout(ctx.vkd, ctx.device, *setLayout);

    de::MovePtr<RayTracingPipeline> rtPipeline = makeMovePtr<RayTracingPipeline>();
    rtPipeline->addShader(VK_SHADER_STAGE_RAYGEN_BIT_KHR, createShaderModule(ctx.vkd, ctx.device, binaries.get("rgen")),
                          0u);
    rtPipeline->addShader(VK_SHADER_STAGE_ANY_HIT_BIT_KHR,
                          createShaderModule(ctx.vkd, ctx.device, binaries.get("ahit")), 1u);
    rtPipeline->addShader(VK_SHADER_STAGE_MISS_BIT_KHR, createShaderModule(ctx.vkd, ctx.device, binaries.get("miss")),
                          2u);
    const auto pipeline = rtPipeline->createPipeline(ctx.vkd, ctx.device, *pipelineLayout);

    const auto rgenSbt    = rtPipeline->createShaderBindingTable(ctx.vkd, ctx.device, *pipeline, ctx.allocator,
                                                                 sgHandleSize, sgBaseAlignment, 0u, 1u);
    const auto hitSbt     = rtPipeline->createShaderBindingTable(ctx.vkd, ctx.device, *pipeline, ctx.allocator,
                                                                 sgHandleSize, sgBaseAlignment, 1u, 1u);
    const auto missSbt    = rtPipeline->createShaderBindingTable(ctx.vkd, ctx.device, *pipeline, ctx.allocator,
                                                                 sgHandleSize, sgBaseAlignment, 2u, 1u);
    const auto rgenRegion = makeStridedDeviceAddressRegionKHR(
        getBufferDeviceAddress(ctx.vkd, ctx.device, rgenSbt->get(), 0), sgHandleSize, sgHandleSize);
    const auto hitRegion = makeStridedDeviceAddressRegionKHR(
        getBufferDeviceAddress(ctx.vkd, ctx.device, hitSbt->get(), 0), sgHandleSize, sgHandleSize);
    const auto missRegion = makeStridedDeviceAddressRegionKHR(
        getBufferDeviceAddress(ctx.vkd, ctx.device, missSbt->get(), 0), sgHandleSize, sgHandleSize);
    const auto callRegion = makeStridedDeviceAddressRegionKHR(0, 0, 0);

    CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    // Traditional residency, which makes the acceleration structure memory host-visible.
    const AccelerationStructBufferProperties bufferProps;
    const auto buildFlags = (VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR | m_params->buildFlags);

    auto srcGeometry = makeGeometry(m_params->indexType, false);
    auto dstGeometry = makeGeometry(m_params->indexType, m_params->moveVertices);

    const de::SharedPtr<BottomLevelAccelerationStructure> srcBlas(makeBottomLevelAccelerationStructure().release());
    srcBlas->setBuildType(m_params->buildType);
    srcBlas->setBuildFlags(buildFlags);
    srcBlas->addGeometry(srcGeometry);

    const de::SharedPtr<BottomLevelAccelerationStructure> dstBlas(makeBottomLevelAccelerationStructure().release());
    dstBlas->setBuildType(m_params->buildType);
    dstBlas->setBuildFlags(buildFlags);
    dstBlas->addGeometry(dstGeometry);

    const auto makeTlas = [&](const de::SharedPtr<BottomLevelAccelerationStructure> &blas)
    {
        auto tlas = makeTopLevelAccelerationStructure();
        tlas->setBuildType(m_params->buildType);
        tlas->setInstanceCount(1u);
        tlas->addInstance(blas);
        tlas->createAndBuild(ctx.vkd, ctx.device, cmdBuffer, ctx.allocator, bufferProps);
        return tlas;
    };

    const auto traceRays = [&](uint32_t resultsIndex)
    {
        ctx.vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipeline);
        ctx.vkd.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, *pipelineLayout, 0u, 1u,
                                      &descriptorSets.at(resultsIndex).get(), 0u, nullptr);
        cmdTraceRays(ctx.vkd, cmdBuffer, &rgenRegion, &missRegion, &hitRegion, &callRegion, kExtent, kExtent, 1u);

        const auto barrier = makeMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
        cmdPipelineMemoryBarrier(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
                                 VK_PIPELINE_STAGE_HOST_BIT, &barrier);
    };

    beginCommandBuffer(ctx.vkd, cmdBuffer);

    srcBlas->createAndBuild(ctx.vkd, ctx.device, cmdBuffer, ctx.allocator, bufferProps);

    // The destination structure memory is filled with garbage on creation, so the update cannot accidentally work by
    // relying on the destination contents.
    dstBlas->create(ctx.vkd, ctx.device, ctx.allocator, bufferProps, 0u);
    dstBlas->build(ctx.vkd, ctx.device, cmdBuffer, srcBlas.get());

    const auto srcTlas = makeTlas(srcBlas);
    const auto dstTlas = makeTlas(dstBlas);

    const std::vector<const TopLevelAccelerationStructure *> tlasPerResults{srcTlas.get(), dstTlas.get(),
                                                                            dstTlas.get()};
    for (uint32_t i = 0u; i < kResultsCount; ++i)
    {
        const auto bufferInfo = makeDescriptorBufferInfo(resultBuffers.at(i)->get(), 0ull, VK_WHOLE_SIZE);
        const VkWriteDescriptorSetAccelerationStructureKHR asInfo = {
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, // VkStructureType sType;
            nullptr,                                                           // const void* pNext;
            1u,                                                                // uint32_t accelerationStructureCount;
            tlasPerResults.at(i)->getPtr(), // const VkAccelerationStructureKHR* pAccelerationStructures;
        };

        DescriptorSetUpdateBuilder()
            .writeSingle(*descriptorSets.at(i), DescriptorSetUpdateBuilder::Location::binding(0u),
                         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufferInfo)
            .writeSingle(*descriptorSets.at(i), DescriptorSetUpdateBuilder::Location::binding(1u),
                         VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, &asInfo)
            .update(ctx.vkd, ctx.device);
    }

    traceRays(kSrcResults);
    traceRays(kDstResults);

    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    // The destination structure must not depend on the source structure after the update.
    {
        auto &srcAlloc = srcBlas->getAllocation();
        std::memset(srcAlloc.getHostPtr(), kTrashValue,
                    static_cast<size_t>(srcBlas->getStructureBuildSizes().accelerationStructureSize));
        flushAlloc(ctx.vkd, ctx.device, srcAlloc);
    }

    VK_CHECK(ctx.vkd.resetCommandPool(ctx.device, *cmd.cmdPool, 0u));
    beginCommandBuffer(ctx.vkd, cmdBuffer);
    traceRays(kDstAfterTrashResults);
    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    const auto srcExpected = getExpectedResults(false);
    const auto dstExpected = (m_params->moveVertices ? getExpectedResults(true) : srcExpected);

    const struct
    {
        uint32_t resultsIndex;
        const std::vector<ExpectedResult> &expected;
        const char *name;
    } checks[] = {
        {kSrcResults, srcExpected, "Source structure"},
        {kDstResults, dstExpected, "Destination structure"},
        {kDstAfterTrashResults, dstExpected, "Destination structure after trashing source"},
    };

    auto &log = m_context.getTestContext().getLog();
    for (const auto &check : checks)
    {
        auto &alloc = resultBuffers.at(check.resultsIndex)->getAllocation();
        invalidateAlloc(ctx.vkd, ctx.device, alloc);
        verifyResults(log, reinterpret_cast<const tcu::UVec4 *>(alloc.getHostPtr()), check.expected, check.name);
    }

    return TestStatus::pass("Pass");
}

} // namespace UpdateCopy

} // namespace

void addBasicBuildingTests(tcu::TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    struct
    {
        vk::VkAccelerationStructureBuildTypeKHR buildType;
        const char *name;
    } buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu_built"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu_built"},
    };

    struct
    {
        BottomTestType testType;
        bool usesAOP;
        const char *name;
    } bottomTestTypes[] = {
        {BottomTestType::TRIANGLES, false, "triangles"},
        {BottomTestType::TRIANGLES, true, "triangles_aop"},
        {BottomTestType::AABBS, false, "aabbs"},
        {BottomTestType::AABBS, true, "aabbs_aop"},
    };

    struct
    {
        TopTestType testType;
        bool usesAOP;
        const char *name;
    } topTestTypes[] = {
        {TopTestType::IDENTICAL_INSTANCES, false, "identical_instances"},
        {TopTestType::IDENTICAL_INSTANCES, true, "identical_instances_aop"},
        {TopTestType::DIFFERENT_INSTANCES, false, "different_instances"},
        {TopTestType::DIFFERENT_INSTANCES, true, "different_instances_aop"},
    };

    struct BuildFlagsData
    {
        VkBuildAccelerationStructureFlagsKHR flags;
        const char *name;
    };

    BuildFlagsData optimizationTypes[] = {
        {VkBuildAccelerationStructureFlagsKHR(0u), "0"},
        {VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR, "fasttrace"},
        {VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR, "fastbuild"},
    };

    BuildFlagsData updateTypes[] = {
        {VkBuildAccelerationStructureFlagsKHR(0u), "0"},
        {VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR, "update"},
    };

    BuildFlagsData compactionTypes[] = {
        {VkBuildAccelerationStructureFlagsKHR(0u), "0"},
        {VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR, "compaction"},
    };

    BuildFlagsData lowMemoryTypes[] = {
        {VkBuildAccelerationStructureFlagsKHR(0u), "0"},
        {VK_BUILD_ACCELERATION_STRUCTURE_LOW_MEMORY_BIT_KHR, "lowmemory"},
    };

    struct
    {
        bool padVertices;
        const char *name;
    } paddingType[] = {
        {false, "nopadding"},
        {true, "padded"},
    };

    struct
    {
        bool topGeneric;
        bool bottomGeneric;
        const char *suffix;
    } createGenericParams[] = {
        {false, false, ""},
        {false, true, "_bottomgeneric"},
        {true, false, "_topgeneric"},
        {true, true, "_bothgeneric"},
    };

    // In order not to create thousands of new test variants for unbound buffer memory on acceleration structure creation, we will
    // set these options on some of the tests.
    de::ModCounter32 unboundedCreationBottomCounter(3u);
    de::ModCounter32 unboundedCreationTopCounter(7u);

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (size_t buildTypeNdx = 0; buildTypeNdx < DE_LENGTH_OF_ARRAY(buildTypes); ++buildTypeNdx)
        {
            de::MovePtr<tcu::TestCaseGroup> buildGroup(
                new tcu::TestCaseGroup(group->getTestContext(), buildTypes[buildTypeNdx].name));

            for (size_t bottomNdx = 0; bottomNdx < DE_LENGTH_OF_ARRAY(bottomTestTypes); ++bottomNdx)
            {
                de::MovePtr<tcu::TestCaseGroup> bottomGroup(
                    new tcu::TestCaseGroup(group->getTestContext(), bottomTestTypes[bottomNdx].name));

                for (size_t topNdx = 0; topNdx < DE_LENGTH_OF_ARRAY(topTestTypes); ++topNdx)
                {
                    de::MovePtr<tcu::TestCaseGroup> topGroup(
                        new tcu::TestCaseGroup(group->getTestContext(), topTestTypes[topNdx].name));

                    for (size_t paddingTypeIdx = 0; paddingTypeIdx < DE_LENGTH_OF_ARRAY(paddingType); ++paddingTypeIdx)
                    {
                        de::MovePtr<tcu::TestCaseGroup> paddingGroup(
                            new tcu::TestCaseGroup(group->getTestContext(), paddingType[paddingTypeIdx].name));

                        for (size_t optimizationNdx = 0; optimizationNdx < DE_LENGTH_OF_ARRAY(optimizationTypes);
                             ++optimizationNdx)
                        {
                            for (size_t updateNdx = 0; updateNdx < DE_LENGTH_OF_ARRAY(updateTypes); ++updateNdx)
                            {
                                for (size_t compactionNdx = 0; compactionNdx < DE_LENGTH_OF_ARRAY(compactionTypes);
                                     ++compactionNdx)
                                {
                                    for (size_t lowMemoryNdx = 0; lowMemoryNdx < DE_LENGTH_OF_ARRAY(lowMemoryTypes);
                                         ++lowMemoryNdx)
                                    {
                                        for (int createGenericIdx = 0;
                                             createGenericIdx < DE_LENGTH_OF_ARRAY(createGenericParams);
                                             ++createGenericIdx)
                                        {
                                            if ((buildTypes[buildTypeNdx].buildType ==
                                                 VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                                                (accStructBufferResTypes[structResidencyNdx].res ==
                                                 ResourceResidency::SPARSE_BINDING))
                                                continue;

                                            std::string testName =
                                                std::string(optimizationTypes[optimizationNdx].name) + "_" +
                                                std::string(updateTypes[updateNdx].name) + "_" +
                                                std::string(compactionTypes[compactionNdx].name) + "_" +
                                                std::string(lowMemoryTypes[lowMemoryNdx].name) +
                                                std::string(createGenericParams[createGenericIdx].suffix);

                                            const bool unboundedCreationBottom =
                                                (static_cast<uint32_t>(unboundedCreationBottomCounter++) == 0u);
                                            const bool unboundedCreationTop =
                                                (static_cast<uint32_t>(unboundedCreationTopCounter++) == 0u);

                                            TestParams testParams{
                                                buildTypes[buildTypeNdx].buildType,
                                                VK_FORMAT_R32G32B32_SFLOAT,
                                                paddingType[paddingTypeIdx].padVertices,
                                                false,
                                                VK_INDEX_TYPE_NONE_KHR,
                                                bottomTestTypes[bottomNdx].testType,
                                                InstanceCullFlags::NONE,
                                                bottomTestTypes[bottomNdx].usesAOP,
                                                createGenericParams[createGenericIdx].bottomGeneric,
                                                unboundedCreationBottom,
                                                topTestTypes[topNdx].testType,
                                                topTestTypes[topNdx].usesAOP,
                                                createGenericParams[createGenericIdx].topGeneric,
                                                unboundedCreationTop,
                                                optimizationTypes[optimizationNdx].flags |
                                                    updateTypes[updateNdx].flags |
                                                    compactionTypes[compactionNdx].flags |
                                                    lowMemoryTypes[lowMemoryNdx].flags,
                                                OT_NONE,
                                                OP_NONE,
                                                RTAS_DEFAULT_SIZE,
                                                RTAS_DEFAULT_SIZE,
                                                de::SharedPtr<TestConfiguration>(new CheckerboardConfiguration()),
                                                0u,
                                                EmptyAccelerationStructureCase::NOT_EMPTY,
                                                InstanceCustomIndexCase::NONE,
                                                false,
                                                false,
                                                0xFFu,
                                                UpdateCase::NONE,
                                                accStructBufferResTypes[structResidencyNdx].res,
                                            };

                                            paddingGroup->addChild(new RayTracingASBasicTestCase(
                                                group->getTestContext(), testName.c_str(), testParams));

                                            // limit number of repeated tests for device_address_commands
                                            if (!unboundedCreationBottom && !unboundedCreationTop &&
                                                (buildTypes[buildTypeNdx].buildType ==
                                                 VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR) &&
                                                (bottomNdx == topNdx) && (paddingTypeIdx == optimizationNdx) &&
                                                (compactionNdx == lowMemoryNdx) && (paddingTypeIdx == lowMemoryNdx))
                                            {
                                                testName += "_device_address";
                                                testParams.useDeviceAddressCommands = true;

                                                paddingGroup->addChild(new RayTracingASBasicTestCase(
                                                    group->getTestContext(), testName.c_str(), testParams));
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        topGroup->addChild(paddingGroup.release());
                    }
                    bottomGroup->addChild(topGroup.release());
                }
                buildGroup->addChild(bottomGroup.release());
            }
            structResidencyGroup->addChild(buildGroup.release());
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addVertexIndexFormatsTests(tcu::TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    struct
    {
        vk::VkAccelerationStructureBuildTypeKHR buildType;
        const char *name;
    } buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu_built"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu_built"},
    };

    const VkFormat vertexFormats[] = {
        // Mandatory formats.
        VK_FORMAT_R32G32_SFLOAT,
        VK_FORMAT_R32G32B32_SFLOAT,
        VK_FORMAT_R16G16_SFLOAT,
        VK_FORMAT_R16G16B16A16_SFLOAT,
        VK_FORMAT_R16G16_SNORM,
        VK_FORMAT_R16G16B16A16_SNORM,

        // Additional formats.
        VK_FORMAT_R8G8_SNORM,
        VK_FORMAT_R8G8B8_SNORM,
        VK_FORMAT_R8G8B8A8_SNORM,
        VK_FORMAT_R16G16B16_SNORM,
        VK_FORMAT_R16G16B16_SFLOAT,
        VK_FORMAT_R32G32B32A32_SFLOAT,
        VK_FORMAT_R64G64_SFLOAT,
        VK_FORMAT_R64G64B64_SFLOAT,
        VK_FORMAT_R64G64B64A64_SFLOAT,
        VK_FORMAT_A2B10G10R10_UNORM_PACK32,
    };

    struct
    {
        VkIndexType indexType;
        const char *name;
    } indexFormats[] = {
        {VK_INDEX_TYPE_NONE_KHR, "index_none"},
        {VK_INDEX_TYPE_UINT16, "index_uint16"},
        {VK_INDEX_TYPE_UINT32, "index_uint32"},
    };

    struct
    {
        bool padVertices;
        bool minAlign;
        const char *name;
    } paddingType[] = {{false, false, "nopadding"}, {true, false, "padded"}, {false, true, "minalign"}};

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (size_t buildTypeNdx = 0; buildTypeNdx < DE_LENGTH_OF_ARRAY(buildTypes); ++buildTypeNdx)
        {
            de::MovePtr<tcu::TestCaseGroup> buildGroup(
                new tcu::TestCaseGroup(group->getTestContext(), buildTypes[buildTypeNdx].name));

            for (size_t vertexFormatNdx = 0; vertexFormatNdx < DE_LENGTH_OF_ARRAY(vertexFormats); ++vertexFormatNdx)
            {
                const auto format     = vertexFormats[vertexFormatNdx];
                const auto formatName = getFormatSimpleName(format);

                de::MovePtr<tcu::TestCaseGroup> vertexFormatGroup(
                    new tcu::TestCaseGroup(group->getTestContext(), formatName.c_str()));

                for (int paddingIdx = 0; paddingIdx < DE_LENGTH_OF_ARRAY(paddingType); ++paddingIdx)
                {
                    de::MovePtr<tcu::TestCaseGroup> paddingGroup(
                        new tcu::TestCaseGroup(group->getTestContext(), paddingType[paddingIdx].name));

                    for (size_t indexFormatNdx = 0; indexFormatNdx < DE_LENGTH_OF_ARRAY(indexFormats); ++indexFormatNdx)
                    {
                        if ((buildTypes[buildTypeNdx].buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                            (accStructBufferResTypes[structResidencyNdx].res == ResourceResidency::SPARSE_BINDING))
                            continue;

                        TestParams testParams{
                            buildTypes[buildTypeNdx].buildType,
                            format,
                            paddingType[paddingIdx].padVertices,
                            paddingType[paddingIdx].minAlign,
                            indexFormats[indexFormatNdx].indexType,
                            BottomTestType::TRIANGLES,
                            InstanceCullFlags::NONE,
                            false,
                            false,
                            false,
                            TopTestType::IDENTICAL_INSTANCES,
                            false,
                            false,
                            false,
                            VkBuildAccelerationStructureFlagsKHR(0u),
                            OT_NONE,
                            OP_NONE,
                            RTAS_DEFAULT_SIZE,
                            RTAS_DEFAULT_SIZE,
                            de::SharedPtr<TestConfiguration>(new SingleTriangleConfiguration()),
                            0u,
                            EmptyAccelerationStructureCase::NOT_EMPTY,
                            InstanceCustomIndexCase::NONE,
                            false,
                            false,
                            0xFFu,
                            UpdateCase::NONE,
                            accStructBufferResTypes[structResidencyNdx].res,
                        };
                        paddingGroup->addChild(new RayTracingASBasicTestCase(
                            group->getTestContext(), indexFormats[indexFormatNdx].name, testParams));
                    }
                    vertexFormatGroup->addChild(paddingGroup.release());
                }
                buildGroup->addChild(vertexFormatGroup.release());
            }
            structResidencyGroup->addChild(buildGroup.release());
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addOperationTestsImpl(tcu::TestCaseGroup *group, const uint32_t workerThreads)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    struct
    {
        OperationType operationType;
        const char *name;
    } operationTypes[] = {
        {OP_COPY, "copy"},
        {OP_COMPACT, "compaction"},
        {OP_SERIALIZE, "serialization"},
    };

    struct
    {
        vk::VkAccelerationStructureBuildTypeKHR buildType;
        const char *name;
    } buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu_built"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu_built"},
    };

    struct
    {
        OperationTarget operationTarget;
        const char *name;
    } operationTargets[] = {
        {OT_TOP_ACCELERATION, "top_acceleration_structure"},
        {OT_BOTTOM_ACCELERATION, "bottom_acceleration_structure"},
    };

    struct
    {
        BottomTestType testType;
        const char *name;
    } bottomTestTypes[] = {
        {BottomTestType::TRIANGLES, "triangles"},
        {BottomTestType::AABBS, "aabbs"},
    };

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (size_t operationTypeNdx = 0; operationTypeNdx < DE_LENGTH_OF_ARRAY(operationTypes); ++operationTypeNdx)
        {
            if (workerThreads > 0)
                if (operationTypes[operationTypeNdx].operationType != OP_COPY &&
                    operationTypes[operationTypeNdx].operationType != OP_SERIALIZE)
                    continue;

            de::MovePtr<tcu::TestCaseGroup> operationTypeGroup(
                new tcu::TestCaseGroup(group->getTestContext(), operationTypes[operationTypeNdx].name));

            for (size_t buildTypeNdx = 0; buildTypeNdx < DE_LENGTH_OF_ARRAY(buildTypes); ++buildTypeNdx)
            {
                if (workerThreads > 0 &&
                    buildTypes[buildTypeNdx].buildType != VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR)
                    continue;

                de::MovePtr<tcu::TestCaseGroup> buildGroup(
                    new tcu::TestCaseGroup(group->getTestContext(), buildTypes[buildTypeNdx].name));

                for (size_t operationTargetNdx = 0; operationTargetNdx < DE_LENGTH_OF_ARRAY(operationTargets);
                     ++operationTargetNdx)
                {
                    de::MovePtr<tcu::TestCaseGroup> operationTargetGroup(
                        new tcu::TestCaseGroup(group->getTestContext(), operationTargets[operationTargetNdx].name));

                    for (size_t testTypeNdx = 0; testTypeNdx < DE_LENGTH_OF_ARRAY(bottomTestTypes); ++testTypeNdx)
                    {
                        for (const bool useDAC : {false, true})
                        {
                            if ((buildTypes[buildTypeNdx].buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                                ((accStructBufferResTypes[structResidencyNdx].res ==
                                  ResourceResidency::SPARSE_BINDING) ||
                                 useDAC))
                                continue;

                            TopTestType topTest =
                                (operationTargets[operationTargetNdx].operationTarget == OT_TOP_ACCELERATION) ?
                                    TopTestType::DIFFERENT_INSTANCES :
                                    TopTestType::IDENTICAL_INSTANCES;

                            TestParams testParams{
                                buildTypes[buildTypeNdx].buildType,
                                VK_FORMAT_R32G32B32_SFLOAT,
                                false,
                                false,
                                VK_INDEX_TYPE_NONE_KHR,
                                bottomTestTypes[testTypeNdx].testType,
                                InstanceCullFlags::NONE,
                                false,
                                false,
                                false,
                                topTest,
                                false,
                                false,
                                false,
                                VkBuildAccelerationStructureFlagsKHR(0u),
                                operationTargets[operationTargetNdx].operationTarget,
                                operationTypes[operationTypeNdx].operationType,
                                RTAS_DEFAULT_SIZE,
                                RTAS_DEFAULT_SIZE,
                                de::SharedPtr<TestConfiguration>(new CheckerboardConfiguration()),
                                workerThreads,
                                EmptyAccelerationStructureCase::NOT_EMPTY,
                                InstanceCustomIndexCase::NONE,
                                useDAC,
                                false,
                                0xFFu,
                                UpdateCase::NONE,
                                accStructBufferResTypes[structResidencyNdx].res,
                            };

                            std::string testName(bottomTestTypes[testTypeNdx].name);
                            if (useDAC)
                                testName += "_dac";

                            operationTargetGroup->addChild(
                                new RayTracingASBasicTestCase(group->getTestContext(), testName.c_str(), testParams));
                        }
                    }
                    buildGroup->addChild(operationTargetGroup.release());
                }
                operationTypeGroup->addChild(buildGroup.release());
            }
            structResidencyGroup->addChild(operationTypeGroup.release());
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addOperationTests(tcu::TestCaseGroup *group)
{
    addOperationTestsImpl(group, 0);
}

void addHostThreadingOperationTests(tcu::TestCaseGroup *group)
{
    const uint32_t threads[] = {1, 2, 3, 4, 8, std::numeric_limits<uint32_t>::max()};

    for (size_t threadsNdx = 0; threadsNdx < DE_LENGTH_OF_ARRAY(threads); ++threadsNdx)
    {
        const std::string groupName =
            threads[threadsNdx] != std::numeric_limits<uint32_t>::max() ? de::toString(threads[threadsNdx]) : "max";

        de::MovePtr<tcu::TestCaseGroup> threadGroup(new tcu::TestCaseGroup(group->getTestContext(), groupName.c_str()));

        addOperationTestsImpl(threadGroup.get(), threads[threadsNdx]);

        group->addChild(threadGroup.release());
    }
}

void addFuncArgTests(tcu::TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    const struct
    {
        vk::VkAccelerationStructureBuildTypeKHR buildType;
        const char *name;
    } buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu_built"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu_built"},
    };

    auto &ctx = group->getTestContext();

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (int buildTypeNdx = 0; buildTypeNdx < DE_LENGTH_OF_ARRAY(buildTypes); ++buildTypeNdx)
        {
            if ((buildTypes[buildTypeNdx].buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                (accStructBufferResTypes[structResidencyNdx].res == ResourceResidency::SPARSE_BINDING))
                continue;

            TestParams testParams{
                buildTypes[buildTypeNdx].buildType,
                VK_FORMAT_R32G32B32_SFLOAT,
                false,
                false,
                VK_INDEX_TYPE_NONE_KHR,
                BottomTestType::TRIANGLES,
                InstanceCullFlags::NONE,
                false,
                false,
                false,
                TopTestType::IDENTICAL_INSTANCES,
                false,
                false,
                false,
                VkBuildAccelerationStructureFlagsKHR(0u),
                OT_NONE,
                OP_NONE,
                RTAS_DEFAULT_SIZE,
                RTAS_DEFAULT_SIZE,
                de::SharedPtr<TestConfiguration>(new SingleTriangleConfiguration()),
                0u,
                EmptyAccelerationStructureCase::NOT_EMPTY,
                InstanceCustomIndexCase::NONE,
                false,
                false,
                0xFFu,
                UpdateCase::NONE,
                accStructBufferResTypes[structResidencyNdx].res,
            };

            structResidencyGroup->addChild(
                new RayTracingASFuncArgTestCase(ctx, buildTypes[buildTypeNdx].name, testParams));
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addInstanceTriangleCullingTests(tcu::TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    const struct
    {
        InstanceCullFlags cullFlags;
        std::string name;
    } cullFlags[] = {
        {InstanceCullFlags::NONE, "noflags"},
        {InstanceCullFlags::COUNTERCLOCKWISE, "ccw"},
        {InstanceCullFlags::CULL_DISABLE, "nocull"},
        {InstanceCullFlags::ALL, "ccw_nocull"},
    };

    const struct
    {
        TopTestType topType;
        std::string name;
    } topType[] = {
        {TopTestType::DIFFERENT_INSTANCES, "transformed"}, // Each instance has its own transformation matrix.
        {TopTestType::IDENTICAL_INSTANCES, "notransform"}, // "Identical" instances, different geometries.
    };

    const struct
    {
        vk::VkAccelerationStructureBuildTypeKHR buildType;
        std::string name;
    } buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu_built"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu_built"},
    };

    const struct
    {
        VkIndexType indexType;
        std::string name;
    } indexFormats[] = {
        {VK_INDEX_TYPE_NONE_KHR, "index_none"},
        {VK_INDEX_TYPE_UINT16, "index_uint16"},
        {VK_INDEX_TYPE_UINT32, "index_uint32"},
    };

    auto &ctx = group->getTestContext();

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (int buildTypeIdx = 0; buildTypeIdx < DE_LENGTH_OF_ARRAY(buildTypes); ++buildTypeIdx)
        {
            de::MovePtr<tcu::TestCaseGroup> buildTypeGroup(
                new tcu::TestCaseGroup(ctx, buildTypes[buildTypeIdx].name.c_str()));

            for (int indexFormatIdx = 0; indexFormatIdx < DE_LENGTH_OF_ARRAY(indexFormats); ++indexFormatIdx)
            {
                de::MovePtr<tcu::TestCaseGroup> indexTypeGroup(
                    new tcu::TestCaseGroup(ctx, indexFormats[indexFormatIdx].name.c_str()));

                for (int topTypeIdx = 0; topTypeIdx < DE_LENGTH_OF_ARRAY(topType); ++topTypeIdx)
                {
                    for (int cullFlagsIdx = 0; cullFlagsIdx < DE_LENGTH_OF_ARRAY(cullFlags); ++cullFlagsIdx)
                    {
                        if ((buildTypes[buildTypeIdx].buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                            (accStructBufferResTypes[structResidencyNdx].res == ResourceResidency::SPARSE_BINDING))
                            continue;

                        const std::string testName = topType[topTypeIdx].name + "_" + cullFlags[cullFlagsIdx].name;

                        TestParams testParams{
                            buildTypes[buildTypeIdx].buildType,
                            VK_FORMAT_R32G32B32_SFLOAT,
                            false,
                            false,
                            indexFormats[indexFormatIdx].indexType,
                            BottomTestType::TRIANGLES,
                            cullFlags[cullFlagsIdx].cullFlags,
                            false,
                            false,
                            false,
                            topType[topTypeIdx].topType,
                            false,
                            false,
                            false,
                            VkBuildAccelerationStructureFlagsKHR(0u),
                            OT_NONE,
                            OP_NONE,
                            RTAS_DEFAULT_SIZE,
                            RTAS_DEFAULT_SIZE,
                            de::SharedPtr<TestConfiguration>(new CheckerboardConfiguration()),
                            0u,
                            EmptyAccelerationStructureCase::NOT_EMPTY,
                            InstanceCustomIndexCase::NONE,
                            false,
                            false,
                            0xFFu,
                            UpdateCase::NONE,
                            accStructBufferResTypes[structResidencyNdx].res,
                        };
                        indexTypeGroup->addChild(new RayTracingASBasicTestCase(ctx, testName.c_str(), testParams));
                    }
                }
                buildTypeGroup->addChild(indexTypeGroup.release());
            }
            structResidencyGroup->addChild(buildTypeGroup.release());
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addDynamicIndexingTests(tcu::TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    auto &ctx = group->getTestContext();

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        structResidencyGroup->addChild(new RayTracingASDynamicIndexingTestCase(
            ctx, "dynamic_indexing", accStructBufferResTypes[structResidencyNdx].res));

        group->addChild(structResidencyGroup.release());
    }
}

void addEmptyAccelerationStructureTests(tcu::TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    const struct
    {
        vk::VkAccelerationStructureBuildTypeKHR buildType;
        std::string name;
    } buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu_built"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu_built"},
    };

    const struct
    {
        VkIndexType indexType;
        std::string name;
    } indexFormats[] = {
        {VK_INDEX_TYPE_NONE_KHR, "index_none"},
        {VK_INDEX_TYPE_UINT16, "index_uint16"},
        {VK_INDEX_TYPE_UINT32, "index_uint32"},
    };

    const struct
    {
        EmptyAccelerationStructureCase emptyASCase;
        std::string name;
    } emptyCases[] = {
        {EmptyAccelerationStructureCase::INACTIVE_TRIANGLES, "inactive_triangles"},
        {EmptyAccelerationStructureCase::INACTIVE_INSTANCES, "inactive_instances"},
        {EmptyAccelerationStructureCase::NO_GEOMETRIES_BOTTOM, "no_geometries_bottom"},
        {EmptyAccelerationStructureCase::NO_PRIMITIVES_TOP, "no_primitives_top"},
        {EmptyAccelerationStructureCase::NO_PRIMITIVES_BOTTOM, "no_primitives_bottom"},
    };

    auto &ctx = group->getTestContext();

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (int buildTypeIdx = 0; buildTypeIdx < DE_LENGTH_OF_ARRAY(buildTypes); ++buildTypeIdx)
        {
            de::MovePtr<tcu::TestCaseGroup> buildTypeGroup(
                new tcu::TestCaseGroup(ctx, buildTypes[buildTypeIdx].name.c_str()));

            for (int indexFormatIdx = 0; indexFormatIdx < DE_LENGTH_OF_ARRAY(indexFormats); ++indexFormatIdx)
            {
                de::MovePtr<tcu::TestCaseGroup> indexTypeGroup(
                    new tcu::TestCaseGroup(ctx, indexFormats[indexFormatIdx].name.c_str()));

                for (int emptyCaseIdx = 0; emptyCaseIdx < DE_LENGTH_OF_ARRAY(emptyCases); ++emptyCaseIdx)
                {
                    if ((buildTypes[buildTypeIdx].buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                        (accStructBufferResTypes[structResidencyNdx].res == ResourceResidency::SPARSE_BINDING))
                        continue;

                    TestParams testParams{
                        buildTypes[buildTypeIdx].buildType,
                        VK_FORMAT_R32G32B32_SFLOAT,
                        false,
                        false,
                        indexFormats[indexFormatIdx].indexType,
                        BottomTestType::TRIANGLES,
                        InstanceCullFlags::NONE,
                        false,
                        false,
                        false,
                        TopTestType::IDENTICAL_INSTANCES,
                        false,
                        false,
                        false,
                        VkBuildAccelerationStructureFlagsKHR(0u),
                        OT_NONE,
                        OP_NONE,
                        RTAS_DEFAULT_SIZE,
                        RTAS_DEFAULT_SIZE,
                        de::SharedPtr<TestConfiguration>(new SingleTriangleConfiguration()),
                        0u,
                        emptyCases[emptyCaseIdx].emptyASCase,
                        InstanceCustomIndexCase::NONE,
                        false,
                        false,
                        0xFFu,
                        UpdateCase::NONE,
                        accStructBufferResTypes[structResidencyNdx].res,
                    };
                    indexTypeGroup->addChild(
                        new RayTracingASBasicTestCase(ctx, emptyCases[emptyCaseIdx].name.c_str(), testParams));
                }
                buildTypeGroup->addChild(indexTypeGroup.release());
            }
            structResidencyGroup->addChild(buildTypeGroup.release());
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addInstanceIndexTests(tcu::TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    const struct
    {
        vk::VkAccelerationStructureBuildTypeKHR buildType;
        std::string name;
    } buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu_built"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu_built"},
    };

    const struct
    {
        InstanceCustomIndexCase customIndexCase;
        std::string name;
    } customIndexCases[] = {
        {InstanceCustomIndexCase::NONE, "no_instance_index"},
        {InstanceCustomIndexCase::ANY_HIT, "ahit"},
        {InstanceCustomIndexCase::CLOSEST_HIT, "chit"},
        {InstanceCustomIndexCase::INTERSECTION, "isec"},
    };

    auto &ctx = group->getTestContext();

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (int buildTypeIdx = 0; buildTypeIdx < DE_LENGTH_OF_ARRAY(buildTypes); ++buildTypeIdx)
        {
            de::MovePtr<tcu::TestCaseGroup> buildTypeGroup(
                new tcu::TestCaseGroup(ctx, buildTypes[buildTypeIdx].name.c_str()));

            for (int customIndexCaseIdx = 0; customIndexCaseIdx < DE_LENGTH_OF_ARRAY(customIndexCases);
                 ++customIndexCaseIdx)
            {
                if ((buildTypes[buildTypeIdx].buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                    (accStructBufferResTypes[structResidencyNdx].res == ResourceResidency::SPARSE_BINDING))
                    continue;

                const auto &idxCase = customIndexCases[customIndexCaseIdx].customIndexCase;
                const auto bottomGeometryType =
                    ((idxCase == InstanceCustomIndexCase::INTERSECTION) ? BottomTestType::AABBS :
                                                                          BottomTestType::TRIANGLES);

                TestParams testParams{
                    buildTypes[buildTypeIdx].buildType,
                    VK_FORMAT_R32G32B32_SFLOAT,
                    false,
                    false,
                    VK_INDEX_TYPE_NONE_KHR,
                    bottomGeometryType,
                    InstanceCullFlags::NONE,
                    false,
                    false,
                    false,
                    TopTestType::IDENTICAL_INSTANCES,
                    false,
                    false,
                    false,
                    VkBuildAccelerationStructureFlagsKHR(0u),
                    OT_NONE,
                    OP_NONE,
                    RTAS_DEFAULT_SIZE,
                    RTAS_DEFAULT_SIZE,
                    de::SharedPtr<TestConfiguration>(new CheckerboardConfiguration()),
                    0u,
                    EmptyAccelerationStructureCase::NOT_EMPTY,
                    customIndexCases[customIndexCaseIdx].customIndexCase,
                    false,
                    false,
                    0xFFu,
                    UpdateCase::NONE,
                    accStructBufferResTypes[structResidencyNdx].res,
                };
                buildTypeGroup->addChild(
                    new RayTracingASBasicTestCase(ctx, customIndexCases[customIndexCaseIdx].name.c_str(), testParams));
            }
            structResidencyGroup->addChild(buildTypeGroup.release());
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addInstanceUpdateTests(tcu::TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    const struct
    {
        vk::VkAccelerationStructureBuildTypeKHR buildType;
        std::string name;
    } buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu_built"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu_built"},
    };

    struct
    {
        OperationType operationType;
        const char *name;
    } operationTypes[] = {
        {OP_UPDATE, "update"},
        {OP_UPDATE_IN_PLACE, "update_in_place"},
        {OP_UPDATE_UNINITIALIZED, "update_uninitialized"},
    };

    auto &ctx = group->getTestContext();

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (int buildTypeIdx = 0; buildTypeIdx < DE_LENGTH_OF_ARRAY(buildTypes); ++buildTypeIdx)
        {
            de::MovePtr<tcu::TestCaseGroup> buildTypeGroup(
                new tcu::TestCaseGroup(ctx, buildTypes[buildTypeIdx].name.c_str()));

            for (int operationTypesIdx = 0; operationTypesIdx < DE_LENGTH_OF_ARRAY(operationTypes); ++operationTypesIdx)
            {
                if ((buildTypes[buildTypeIdx].buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                    (accStructBufferResTypes[structResidencyNdx].res == ResourceResidency::SPARSE_BINDING))
                    continue;

                TestParams testParams{
                    buildTypes[buildTypeIdx].buildType,
                    VK_FORMAT_R32G32B32_SFLOAT,
                    false,
                    false,
                    VK_INDEX_TYPE_NONE_KHR,
                    BottomTestType::TRIANGLES,
                    InstanceCullFlags::NONE,
                    false,
                    false,
                    false,
                    TopTestType::IDENTICAL_INSTANCES,
                    false,
                    false,
                    false,
                    VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR,
                    OT_TOP_ACCELERATION,
                    operationTypes[operationTypesIdx].operationType,
                    RTAS_DEFAULT_SIZE,
                    RTAS_DEFAULT_SIZE,
                    de::SharedPtr<TestConfiguration>(new SingleTriangleConfiguration()),
                    0u,
                    EmptyAccelerationStructureCase::NOT_EMPTY,
                    InstanceCustomIndexCase::NONE,
                    false,
                    false,
                    0xFFu,
                    UpdateCase::NONE,
                    accStructBufferResTypes[structResidencyNdx].res,
                };
                buildTypeGroup->addChild(
                    new RayTracingASBasicTestCase(ctx, operationTypes[operationTypesIdx].name, testParams));
            }
            structResidencyGroup->addChild(buildTypeGroup.release());
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addInstanceRayCullMaskTests(tcu::TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    const struct
    {
        vk::VkAccelerationStructureBuildTypeKHR buildType;
        std::string name;
    } buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu_built"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu_built"},
    };

    const struct
    {
        InstanceCustomIndexCase customIndexCase;
        std::string name;
    } customIndexCases[] = {
        {InstanceCustomIndexCase::ANY_HIT, "ahit"},
        {InstanceCustomIndexCase::CLOSEST_HIT, "chit"},
        {InstanceCustomIndexCase::INTERSECTION, "isec"},
    };

    const struct
    {
        uint32_t cullMask;
        std::string name;
    } cullMask[] = {
        {0x000000AAu, "4_bits"},
        {0x00000055u, "4_bits_reverse"},
        {0xAAAAAAAAu, "16_bits"},
        {0x55555555u, "16_bits_reverse"},
    };

    auto &ctx = group->getTestContext();

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (int buildTypeIdx = 0; buildTypeIdx < DE_LENGTH_OF_ARRAY(buildTypes); ++buildTypeIdx)
        {
            de::MovePtr<tcu::TestCaseGroup> buildTypeGroup(
                new tcu::TestCaseGroup(ctx, buildTypes[buildTypeIdx].name.c_str()));

            for (int customIndexCaseIdx = 0; customIndexCaseIdx < DE_LENGTH_OF_ARRAY(customIndexCases);
                 ++customIndexCaseIdx)
            {
                de::MovePtr<tcu::TestCaseGroup> customIndexCaseGroup(
                    new tcu::TestCaseGroup(ctx, customIndexCases[customIndexCaseIdx].name.c_str()));

                for (int cullMaskIdx = 0; cullMaskIdx < DE_LENGTH_OF_ARRAY(cullMask); ++cullMaskIdx)
                {
                    if ((buildTypes[buildTypeIdx].buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                        (accStructBufferResTypes[structResidencyNdx].res == ResourceResidency::SPARSE_BINDING))
                        continue;

                    const auto &idxCase = customIndexCases[customIndexCaseIdx].customIndexCase;
                    const auto bottomGeometryType =
                        ((idxCase == InstanceCustomIndexCase::INTERSECTION) ? BottomTestType::AABBS :
                                                                              BottomTestType::TRIANGLES);

                    TestParams testParams{
                        buildTypes[buildTypeIdx].buildType,
                        VK_FORMAT_R32G32B32_SFLOAT,
                        false,
                        false,
                        VK_INDEX_TYPE_NONE_KHR,
                        bottomGeometryType,
                        InstanceCullFlags::NONE,
                        false,
                        false,
                        false,
                        TopTestType::IDENTICAL_INSTANCES,
                        false,
                        false,
                        false,
                        VkBuildAccelerationStructureFlagsKHR(0u),
                        OT_NONE,
                        OP_NONE,
                        RTAS_DEFAULT_SIZE,
                        RTAS_DEFAULT_SIZE,
                        de::SharedPtr<TestConfiguration>(new CheckerboardConfiguration()),
                        0u,
                        EmptyAccelerationStructureCase::NOT_EMPTY,
                        customIndexCases[customIndexCaseIdx].customIndexCase,
                        false,
                        true,
                        cullMask[cullMaskIdx].cullMask,
                        UpdateCase::NONE,
                        accStructBufferResTypes[structResidencyNdx].res,
                    };
                    customIndexCaseGroup->addChild(
                        new RayTracingASBasicTestCase(ctx, cullMask[cullMaskIdx].name.c_str(), testParams));
                }
                buildTypeGroup->addChild(customIndexCaseGroup.release());
            }
            structResidencyGroup->addChild(buildTypeGroup.release());
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addGetDeviceAccelerationStructureCompabilityTests(tcu::TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    struct
    {
        vk::VkAccelerationStructureBuildTypeKHR buildType;
        std::string name;
    } const buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu_built"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu_built"},
    };

    struct
    {
        OperationTarget target;
        std::string name;
    } const targets[] = {
        {OT_TOP_ACCELERATION, "top"},
        {OT_BOTTOM_ACCELERATION, "bottom"},
    };

    auto &ctx = group->getTestContext();

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (int buildTypeIdx = 0; buildTypeIdx < DE_LENGTH_OF_ARRAY(buildTypes); ++buildTypeIdx)
        {
            de::MovePtr<tcu::TestCaseGroup> buildTypeGroup(
                new tcu::TestCaseGroup(ctx, buildTypes[buildTypeIdx].name.c_str()));

            for (int targetIdx = 0; targetIdx < DE_LENGTH_OF_ARRAY(targets); ++targetIdx)
            {
                if ((buildTypes[buildTypeIdx].buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                    (accStructBufferResTypes[structResidencyNdx].res == ResourceResidency::SPARSE_BINDING))
                    continue;

                TestParams testParams{
                    buildTypes[buildTypeIdx].buildType, // buildType        - are we making AS on CPU or GPU
                    VK_FORMAT_R32G32B32_SFLOAT,         // vertexFormat
                    false,                              // padVertices
                    false,                              // minAlign
                    VK_INDEX_TYPE_NONE_KHR,             // indexType
                    BottomTestType::TRIANGLES, // bottomTestType    - what kind of geometry is stored in bottom AS
                    InstanceCullFlags::NONE,   // cullFlags        - Flags for instances, if needed.
                    false,                     // bottomUsesAOP    - does bottom AS use arrays, or arrays of pointers
                    false,                     // bottomGeneric    - Bottom created as generic AS type.
                    false, // bottomUnboundedCreation - Create BLAS using buffers with unbounded memory.
                    TopTestType::
                        IDENTICAL_INSTANCES, // topTestType        - If instances are identical then bottom geometries must have different vertices/aabbs
                    false, // topUsesAOP        - does top AS use arrays, or arrays of pointers
                    false, // topGeneric        - Top created as generic AS type.
                    false, // topUnboundedCreation - Create TLAS using buffers with unbounded memory.
                    VkBuildAccelerationStructureFlagsKHR(0u),                          // buildFlags
                    targets[targetIdx].target,                                         // operationTarget
                    OP_NONE,                                                           // operationType
                    RTAS_DEFAULT_SIZE,                                                 // width
                    RTAS_DEFAULT_SIZE,                                                 // height
                    de::SharedPtr<TestConfiguration>(new CheckerboardConfiguration()), // testConfiguration
                    0u,                                                                // workerThreadsCount
                    EmptyAccelerationStructureCase::NOT_EMPTY,                         // emptyASCase
                    InstanceCustomIndexCase::NONE,                                     // instanceCustomIndexCase
                    false,                                                             // useDeviceAddressCommands
                    false,                                                             // useCullMask
                    0xFFu,                                                             // cullMask
                    UpdateCase::NONE,                                                  // updateCase
                    accStructBufferResTypes[structResidencyNdx].res,                   // resourceResidency
                };
                buildTypeGroup->addChild(new RayTracingDeviceASCompabilityKHRTestCase(
                    ctx, targets[targetIdx].name.c_str(), de::SharedPtr<TestParams>(new TestParams(testParams))));
            }
            structResidencyGroup->addChild(buildTypeGroup.release());
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addUpdateHeaderBottomAddressTests(tcu::TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    struct
    {
        vk::VkAccelerationStructureBuildTypeKHR buildType;
        std::string name;
    } const buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu_built"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu_built"},
    };

    struct
    {
        TopTestType type;
        std::string name;
    } const instTypes[] = {
        {TopTestType::IDENTICAL_INSTANCES, "the_same_instances"},
        {TopTestType::DIFFERENT_INSTANCES, "different_instances"},
        {TopTestType::MIX_INSTANCES, "mix_same_diff_instances"},
    };

    auto &ctx = group->getTestContext();

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (int buildTypeIdx = 0; buildTypeIdx < DE_LENGTH_OF_ARRAY(buildTypes); ++buildTypeIdx)
        {
            de::MovePtr<tcu::TestCaseGroup> buildTypeGroup(
                new tcu::TestCaseGroup(ctx, buildTypes[buildTypeIdx].name.c_str()));

            for (int instTypeIdx = 0; instTypeIdx < DE_LENGTH_OF_ARRAY(instTypes); ++instTypeIdx)
            {
                if ((buildTypes[buildTypeIdx].buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                    (accStructBufferResTypes[structResidencyNdx].res == ResourceResidency::SPARSE_BINDING))
                    continue;

                TestParams testParams{
                    buildTypes[buildTypeIdx].buildType,              // buildType
                    VK_FORMAT_R32G32B32_SFLOAT,                      // vertexFormat
                    false,                                           // padVertices
                    false,                                           // minAlign
                    VK_INDEX_TYPE_NONE_KHR,                          // indexType
                    BottomTestType::TRIANGLES,                       // bottomTestType
                    InstanceCullFlags::NONE,                         // cullFlags
                    false,                                           // bottomUsesAOP
                    false,                                           // bottomGeneric
                    false,                                           // bottomUnboundedCreation
                    instTypes[instTypeIdx].type,                     // topTestType
                    false,                                           // topUsesAOP
                    false,                                           // topGeneric
                    false,                                           // topUnboundedCreation
                    VkBuildAccelerationStructureFlagsKHR(0u),        // buildFlags
                    OT_TOP_ACCELERATION,                             // operationTarget
                    OP_NONE,                                         // operationType
                    RTAS_DEFAULT_SIZE,                               // width
                    RTAS_DEFAULT_SIZE,                               // height
                    de::SharedPtr<TestConfiguration>(nullptr),       // testConfiguration
                    0u,                                              // workerThreadsCount
                    EmptyAccelerationStructureCase::NOT_EMPTY,       // emptyASCase
                    InstanceCustomIndexCase::NONE,                   // instanceCustomIndexCase
                    false,                                           // useDeviceAddressCommands
                    false,                                           // useCullMask
                    0xFFu,                                           // cullMask
                    UpdateCase::NONE,                                // updateCase
                    accStructBufferResTypes[structResidencyNdx].res, // resourceResidency
                };
                buildTypeGroup->addChild(new RayTracingHeaderBottomAddressTestCase(
                    ctx, instTypes[instTypeIdx].name.c_str(), de::SharedPtr<TestParams>(new TestParams(testParams))));
            }
            structResidencyGroup->addChild(buildTypeGroup.release());
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addQueryPoolResultsTests(TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    std::pair<VkAccelerationStructureBuildTypeKHR, const char *> const buildTypes[]{
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu"},
    };

    std::pair<bool, const char *> const storeTypes[]{{false, "memory"}, {true, "buffer"}};

    std::pair<QueryPoolResultsParams::Type, const char *> const queryTypes[]{
        {QueryPoolResultsParams::Type::StructureSize, "structure_size"},
        {QueryPoolResultsParams::Type::PointerCount, "pointer_count"}};

    std::pair<bool, const char *> const buildWithCompacted[]{{false, "no_compacted"}, {true, "enable_compacted"}};

    std::pair<bool, const char *> const availabilityTypes[]{{false, "none"}, {true, "availability_bit"}};

    auto &testContext = group->getTestContext();

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (const auto &buildType : buildTypes)
        {
            auto buildTypeGroup = makeMovePtr<TestCaseGroup>(testContext, buildType.second);
            for (const auto &compacted : buildWithCompacted)
            {
                auto buildCompactedGroup = makeMovePtr<TestCaseGroup>(testContext, compacted.second);
                for (const auto &storeType : storeTypes)
                {
                    auto storeTypeGroup = makeMovePtr<TestCaseGroup>(testContext, storeType.second);
                    for (const auto &queryType : queryTypes)
                    {
                        if ((buildType.first == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                            (accStructBufferResTypes[structResidencyNdx].res == ResourceResidency::SPARSE_BINDING))
                            continue;

                        auto queryTypeGroup = makeMovePtr<TestCaseGroup>(testContext, queryType.second);
                        for (const auto &availabilityType : availabilityTypes)
                        {
                            if (availabilityType.first)
                            {
                                if (storeType.first)
                                    continue;
                                if (queryType.first == QueryPoolResultsParams::Type::StructureSize &&
                                    buildType.first == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR)
                                    continue;
                                if (buildType.first == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR)
                                    continue;
                            }

                            QueryPoolResultsParams p;
                            p.buildType           = buildType.first;
                            p.inVkBuffer          = storeType.first;
                            p.queryType           = queryType.first;
                            p.blasCount           = 5;
                            p.compacted           = compacted.first;
                            p.accStructRes        = accStructBufferResTypes[structResidencyNdx].res;
                            p.queryAvailablityBit = availabilityType.first;

                            queryTypeGroup->addChild(
                                new QueryPoolResultsCase(testContext, availabilityType.second, makeSharedFrom(p)));
                        }
                        storeTypeGroup->addChild(queryTypeGroup.release());
                    }
                    buildCompactedGroup->addChild(storeTypeGroup.release());
                }
                buildTypeGroup->addChild(buildCompactedGroup.release());
            }
            structResidencyGroup->addChild(buildTypeGroup.release());
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addCopyWithinPipelineTests(TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    std::pair<VkAccelerationStructureBuildTypeKHR, const char *> const buildTypes[]{
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu"},
    };
    std::pair<CopyWithinPipelineParams::Type, const char *> const testTypes[]{
        {CopyWithinPipelineParams::Type::StageASCopyBit, "stage_as_copy_bit"},
        {CopyWithinPipelineParams::Type::StageAllTransferBit, "stage_all_transfer"},
        {CopyWithinPipelineParams::Type::AccessSBTReadBit, "access_sbt_read"}};

    auto &testContext = group->getTestContext();

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (const auto &buildType : buildTypes)
        {
            auto buildTypeGroup = makeMovePtr<TestCaseGroup>(testContext, buildType.second);
            for (const auto &testType : testTypes)
            {
                if ((buildType.first == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                    (accStructBufferResTypes[structResidencyNdx].res == ResourceResidency::SPARSE_BINDING))
                    continue;

                CopyWithinPipelineParams p;
                p.width        = 16;
                p.height       = 16;
                p.build        = buildType.first;
                p.type         = testType.first;
                p.resResidency = accStructBufferResTypes[structResidencyNdx].res;

                buildTypeGroup->addChild(new PipelineStageASCase(testContext, testType.second, makeSharedFrom(p)));
            }
            structResidencyGroup->addChild(buildTypeGroup.release());
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addUpdateTests(TestCaseGroup *group)
{
    struct
    {
        ResourceResidency res;
        const char *name;
    } accStructBufferResTypes[] = {
        {ResourceResidency::TRADITIONAL, "traditional_structures"},
        {ResourceResidency::SPARSE_BINDING, "sparse_binding_structures"},
    };

    const struct
    {
        vk::VkAccelerationStructureBuildTypeKHR buildType;
        std::string name;
    } buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu"},
    };

    struct
    {
        UpdateCase updateType;
        const char *name;
    } updateTypes[] = {
        {UpdateCase::VERTICES, "vertices"},     {UpdateCase::INDICES, "indices"},
        {UpdateCase::TRANSFORM, "transform"},   {UpdateCase::GEOMETRY_TRANSFORM, "geometry_transform"},
        {UpdateCase::DEGENERATE, "degenerate"},
    };

    struct
    {
        OperationType operationType;
        const char *name;
    } operationTypes[] = {
        {OP_NONE, "normal"},
        {OP_COMPACT, "compact"},
    };

    auto &ctx = group->getTestContext();

    for (size_t structResidencyNdx = 0; structResidencyNdx < DE_LENGTH_OF_ARRAY(accStructBufferResTypes);
         ++structResidencyNdx)
    {
        de::MovePtr<tcu::TestCaseGroup> structResidencyGroup(
            new tcu::TestCaseGroup(group->getTestContext(), accStructBufferResTypes[structResidencyNdx].name));

        for (int buildTypeIdx = 0; buildTypeIdx < DE_LENGTH_OF_ARRAY(buildTypes); ++buildTypeIdx)
        {
            de::MovePtr<tcu::TestCaseGroup> buildTypeGroup(
                new tcu::TestCaseGroup(ctx, buildTypes[buildTypeIdx].name.c_str()));

            for (int operationTypeIdx = 0; operationTypeIdx < DE_LENGTH_OF_ARRAY(operationTypes); ++operationTypeIdx)
            {
                de::MovePtr<tcu::TestCaseGroup> operationTypeGroup(
                    new tcu::TestCaseGroup(ctx, operationTypes[operationTypeIdx].name));

                for (int updateTypesIdx = 0; updateTypesIdx < DE_LENGTH_OF_ARRAY(updateTypes); ++updateTypesIdx)
                {
                    if ((buildTypes[buildTypeIdx].buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                        (accStructBufferResTypes[structResidencyNdx].res == ResourceResidency::SPARSE_BINDING))
                        continue;
                    if ((buildTypes[buildTypeIdx].buildType == VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR) &&
                        (updateTypes[updateTypesIdx].updateType == UpdateCase::GEOMETRY_TRANSFORM))
                        continue;

                    // Base build flags for update
                    VkBuildAccelerationStructureFlagsKHR buildFlags =
                        VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;

                    // Add compaction flag if needed
                    if (operationTypes[operationTypeIdx].operationType == OP_COMPACT)
                        buildFlags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;

                    TestParams testParams{
                        buildTypes[buildTypeIdx].buildType,
                        VK_FORMAT_R32G32B32_SFLOAT,
                        false,
                        false,
                        VK_INDEX_TYPE_UINT16,
                        BottomTestType::TRIANGLES,
                        InstanceCullFlags::NONE,
                        false,
                        false,
                        false,
                        TopTestType::IDENTICAL_INSTANCES,
                        false,
                        false,
                        false,
                        buildFlags,
                        OT_TOP_ACCELERATION,
                        operationTypes[operationTypeIdx].operationType,
                        RTAS_DEFAULT_SIZE,
                        RTAS_DEFAULT_SIZE,
                        de::SharedPtr<TestConfiguration>(new UpdateableASConfiguration()),
                        0u,
                        EmptyAccelerationStructureCase::NOT_EMPTY,
                        InstanceCustomIndexCase::NONE,
                        false,
                        false,
                        0xFFu,
                        updateTypes[updateTypesIdx].updateType,
                        accStructBufferResTypes[structResidencyNdx].res,
                    };
                    operationTypeGroup->addChild(new ASUpdateCase(ctx, updateTypes[updateTypesIdx].name, testParams));
                }
                buildTypeGroup->addChild(operationTypeGroup.release());
            }
            structResidencyGroup->addChild(buildTypeGroup.release());
        }
        group->addChild(structResidencyGroup.release());
    }
}

void addUpdateCopyCases(tcu::TestCaseGroup *group, VkAccelerationStructureBuildTypeKHR buildType,
                        VkBuildAccelerationStructureFlagsKHR buildFlags)
{
    const struct
    {
        VkIndexType indexType;
        const char *name;
    } indexTypes[] = {
        {VK_INDEX_TYPE_NONE_KHR, "non_indexed"},
        {VK_INDEX_TYPE_UINT32, "indexed"},
    };

    auto &testCtx = group->getTestContext();

    for (const bool moveVertices : {false, true})
        for (const auto &indexType : indexTypes)
        {
            const std::string name =
                std::string(moveVertices ? "moved_vertices" : "same_vertices") + "_" + indexType.name;
            const auto params = std::make_shared<const UpdateCopy::Params>(
                UpdateCopy::Params{buildType, buildFlags, indexType.indexType, moveVertices});
            group->addChild(new UpdateCopy::Case(testCtx, name, params));
        }
}

void addUpdateCopyBuildTypeTests(tcu::TestCaseGroup *group, VkAccelerationStructureBuildTypeKHR buildType)
{
    const struct
    {
        VkBuildAccelerationStructureFlagsKHR buildFlags;
        const char *name;
    } buildFlagCases[] = {
        {0u, "no_preference"},
        {VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR, "prefer_fast_trace"},
        {VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR, "prefer_fast_build"},
    };

    for (const auto &flagsCase : buildFlagCases)
    {
        const auto buildFlags = flagsCase.buildFlags;
        addTestGroup2(group, flagsCase.name,
                      [buildType, buildFlags](tcu::TestCaseGroup *flagsGroup)
                      { addUpdateCopyCases(flagsGroup, buildType, buildFlags); });
    }
}

void addUpdateCopyTests(tcu::TestCaseGroup *group)
{
    const struct
    {
        VkAccelerationStructureBuildTypeKHR buildType;
        const char *name;
    } buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu_built"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu_built"},
    };

    for (const auto &buildTypeCase : buildTypes)
    {
        const auto buildType = buildTypeCase.buildType;
        addTestGroup2(group, buildTypeCase.name,
                      [buildType](tcu::TestCaseGroup *buildTypeGroup)
                      { addUpdateCopyBuildTypeTests(buildTypeGroup, buildType); });
    }
}

void addComplexGeometryTests(tcu::TestCaseGroup *group)
{
    struct ModelInfo
    {
        ComplexGeometryModel model;
        const char *name;
    };

    const ModelInfo models[] = {
        {ComplexGeometryModel::ICOSPHERE, "icosphere"},
        {ComplexGeometryModel::TERRAIN, "terrain"},
        {ComplexGeometryModel::TORUSKNOT, "torusknot"},
        {ComplexGeometryModel::TRIANGLESOUP, "trianglesoup"},
    };

    const struct
    {
        vk::VkAccelerationStructureBuildTypeKHR buildType;
        const char *name;
    } buildTypes[] = {
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, "gpu"},
        {VK_ACCELERATION_STRUCTURE_BUILD_TYPE_HOST_KHR, "cpu"},
    };

    const struct
    {
        VkIndexType indexType;
        const char *name;
    } indexTypes[] = {
        {VK_INDEX_TYPE_NONE_KHR, "no_indices"},
        {VK_INDEX_TYPE_UINT16, "uint16_indices"},
        {VK_INDEX_TYPE_UINT32, "uint32_indices"},
    };

    const struct
    {
        VkBuildAccelerationStructureFlagsKHR flags;
        const char *name;
    } buildFlagVariants[] = {
        {0u, "default"},
        {VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR, "fast_trace"},
        {VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR, "fast_build"},
        {VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR, "compaction"},
    };

    const struct
    {
        TopTestType topType;
        const char *name;
    } topTestTypes[] = {
        {TopTestType::IDENTICAL_INSTANCES, "single_instance"},
        {TopTestType::DIFFERENT_INSTANCES, "multiple_instances"},
    };

    auto &ctx = group->getTestContext();

    for (const auto &buildType : buildTypes)
    {
        de::MovePtr<tcu::TestCaseGroup> buildTypeGroup(new tcu::TestCaseGroup(ctx, buildType.name));

        for (const auto &model : models)
        {
            de::MovePtr<tcu::TestCaseGroup> modelGroup(new tcu::TestCaseGroup(ctx, model.name));

            for (const auto &indexType : indexTypes)
            {
                de::MovePtr<tcu::TestCaseGroup> indexGroup(new tcu::TestCaseGroup(ctx, indexType.name));

                for (const auto &buildFlags : buildFlagVariants)
                {
                    de::MovePtr<tcu::TestCaseGroup> flagsGroup(new tcu::TestCaseGroup(ctx, buildFlags.name));

                    for (const auto &topType : topTestTypes)
                    {
                        TestParams testParams{
                            buildType.buildType,
                            VK_FORMAT_R32G32B32_SFLOAT,
                            false,
                            false,
                            indexType.indexType,
                            BottomTestType::TRIANGLES,
                            InstanceCullFlags::NONE,
                            false,
                            false,
                            false,
                            topType.topType,
                            false,
                            false,
                            false,
                            buildFlags.flags,
                            OT_BOTTOM_ACCELERATION,
                            OP_NONE,
                            256u,
                            256u,
                            de::SharedPtr<TestConfiguration>(new ComplexGeometryConfiguration()),
                            0u,
                            EmptyAccelerationStructureCase::NOT_EMPTY,
                            InstanceCustomIndexCase::NONE,
                            false,
                            true,
                            0xFFu,
                            UpdateCase::NONE,
                            ResourceResidency::TRADITIONAL,
                            model.model,
                        };

                        flagsGroup->addChild(new RayTracingASComplexGeometryTestCase(ctx, topType.name, testParams));
                    }

                    indexGroup->addChild(flagsGroup.release());
                }

                modelGroup->addChild(indexGroup.release());
            }

            buildTypeGroup->addChild(modelGroup.release());
        }

        group->addChild(buildTypeGroup.release());
    }
}

tcu::TestCaseGroup *createAccelerationStructuresTests(tcu::TestContext &testCtx)
{
    de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "acceleration_structures"));

    // Test building AS with different build types, build flags and geometries/instances using arrays or arrays of pointers
    addTestGroup(group.get(), "flags", addBasicBuildingTests);
    // Test building AS with different vertex and index formats
    addTestGroup(group.get(), "format", addVertexIndexFormatsTests);
    // Test copying, compaction and serialization of AS
    addTestGroup(group.get(), "operations", addOperationTests);
    // Test host threading operations
    addTestGroup(group.get(), "host_threading", addHostThreadingOperationTests);
    // Test using AS as function argument using both pointers and bare values
    addTestGroup(group.get(), "function_argument", addFuncArgTests);
    // Test building AS with counterclockwise triangles and/or disabling face culling
    addTestGroup(group.get(), "instance_triangle_culling", addInstanceTriangleCullingTests);
    // Test for CullMaskKHR builtin as a part of VK_KHR_ray_tracing_maintenance1
    addTestGroup(group.get(), "ray_cull_mask", addInstanceRayCullMaskTests);
    // Exercise dynamic indexing of acceleration structures
    addTestGroup(group.get(), "dynamic_indexing", addDynamicIndexingTests);
    // Test building empty acceleration structures using different methods
    addTestGroup(group.get(), "empty", addEmptyAccelerationStructureTests);
    // Test using different values for the instance index and checking them in shaders
    addTestGroup(group.get(), "instance_index", addInstanceIndexTests);
    // Test updating instance index using both in-place and separate src/dst acceleration structures
    addTestGroup(group.get(), "instance_update", addInstanceUpdateTests);
    addTestGroup(group.get(), "device_compability_khr", addGetDeviceAccelerationStructureCompabilityTests);
    addTestGroup(group.get(), "header_bottom_address", addUpdateHeaderBottomAddressTests);
    // Test for a new VkQueryPool queries for VK_KHR_ray_tracing_maintenance1
    addTestGroup(group.get(), "query_pool_results", addQueryPoolResultsTests);
    // Tests ACCELLERATION_STRUCTURE_COPY and ACCESS_2_SBT_READ with VK_KHR_ray_tracing_maintenance1
    addTestGroup(group.get(), "copy_within_pipeline", addCopyWithinPipelineTests);
    // Tests updating AS via replacing vertex/index/transform buffers
    addTestGroup(group.get(), "update", addUpdateTests);
    // Tests updating bottom-level AS using a source structure different from the destination
    addTestGroup2(group.get(), "update_copy", addUpdateCopyTests);
    // Tests using complex geometry models to verify AS functionality with realistic geometry
    addTestGroup(group.get(), "complex_geometry", addComplexGeometryTests);

    return group.release();
}

} // namespace RayTracing

} // namespace vkt
