/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2016 The Khronos Group Inc.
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
 * \brief Clipping tests
 *//*--------------------------------------------------------------------*/

#include "vktClippingTests.hpp"
#include "vktTestCase.hpp"
#include "vktTestGroupUtil.hpp"
#include "vktTestCaseUtil.hpp"
#include "vktDrawUtil.hpp"
#include "vkRefUtil.hpp"
#include "vkTypeUtil.hpp"
#include "vkImageUtil.hpp"
#include "tcuImageCompare.hpp"
#include "tcuTestLog.hpp"
#include "tcuVectorUtil.hpp"
#include "tcuTextureUtil.hpp"
#include "tcuCommandLine.hpp"
#include "deUniquePtr.hpp"
#include "deStringUtil.hpp"
#include "deSTLUtil.hpp"
#include "deRandom.hpp"
#include "vkObjUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkBufferWithMemory.hpp"

#include <cmath>
#include <cstring>
#include <iomanip>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace vkt::clipping
{
namespace
{
using namespace vk;
using de::MovePtr;
using tcu::IVec2;
using tcu::UVec2;
using tcu::Vec4;
using namespace drawutil;

enum TestConstants
{
    RENDER_SIZE                          = 16,
    RENDER_SIZE_LARGE                    = 128,
    NUM_RENDER_PIXELS                    = RENDER_SIZE * RENDER_SIZE,
    NUM_PATCH_CONTROL_POINTS             = 3,
    MAX_CLIP_DISTANCES                   = 8,
    MAX_CULL_DISTANCES                   = 8,
    MAX_COMBINED_CLIP_AND_CULL_DISTANCES = 8,
};

enum FeatureFlagBits
{
    FEATURE_TESSELLATION_SHADER                         = 1u << 0,
    FEATURE_GEOMETRY_SHADER                             = 1u << 1,
    FEATURE_SHADER_FLOAT_64                             = 1u << 2,
    FEATURE_VERTEX_PIPELINE_STORES_AND_ATOMICS          = 1u << 3,
    FEATURE_FRAGMENT_STORES_AND_ATOMICS                 = 1u << 4,
    FEATURE_SHADER_TESSELLATION_AND_GEOMETRY_POINT_SIZE = 1u << 5,
    FEATURE_DEPTH_CLAMP                                 = 1u << 6,
    FEATURE_LARGE_POINTS                                = 1u << 7,
    FEATURE_WIDE_LINES                                  = 1u << 8,
    FEATURE_SHADER_CLIP_DISTANCE                        = 1u << 9,
    FEATURE_SHADER_CULL_DISTANCE                        = 1u << 10,
};
typedef uint32_t FeatureFlags;

void requireFeatures(const InstanceInterface &vki, const VkPhysicalDevice physDevice, const FeatureFlags flags)
{
    const VkPhysicalDeviceFeatures features = getPhysicalDeviceFeatures(vki, physDevice);

    if (((flags & FEATURE_TESSELLATION_SHADER) != 0) && !features.tessellationShader)
        throw tcu::NotSupportedError("Tessellation shader not supported");

    if (((flags & FEATURE_GEOMETRY_SHADER) != 0) && !features.geometryShader)
        throw tcu::NotSupportedError("Geometry shader not supported");

    if (((flags & FEATURE_SHADER_FLOAT_64) != 0) && !features.shaderFloat64)
        throw tcu::NotSupportedError("Double-precision floats not supported");

    if (((flags & FEATURE_VERTEX_PIPELINE_STORES_AND_ATOMICS) != 0) && !features.vertexPipelineStoresAndAtomics)
        throw tcu::NotSupportedError("SSBO and image writes not supported in vertex pipeline");

    if (((flags & FEATURE_FRAGMENT_STORES_AND_ATOMICS) != 0) && !features.fragmentStoresAndAtomics)
        throw tcu::NotSupportedError("SSBO and image writes not supported in fragment shader");

    if (((flags & FEATURE_SHADER_TESSELLATION_AND_GEOMETRY_POINT_SIZE) != 0) &&
        !features.shaderTessellationAndGeometryPointSize)
        throw tcu::NotSupportedError("Tessellation and geometry shaders don't support PointSize built-in");

    if (((flags & FEATURE_DEPTH_CLAMP) != 0) && !features.depthClamp)
        throw tcu::NotSupportedError("Depth clamp not supported");

    if (((flags & FEATURE_LARGE_POINTS) != 0) && !features.largePoints)
        throw tcu::NotSupportedError("Large points not supported");

    if (((flags & FEATURE_WIDE_LINES) != 0) && !features.wideLines)
        throw tcu::NotSupportedError("Wide lines not supported");

    if (((flags & FEATURE_SHADER_CLIP_DISTANCE) != 0) && !features.shaderClipDistance)
        throw tcu::NotSupportedError("Shader ClipDistance not supported");

    if (((flags & FEATURE_SHADER_CULL_DISTANCE) != 0) && !features.shaderCullDistance)
        throw tcu::NotSupportedError("Shader CullDistance not supported");
}

std::vector<Vec4> genVertices(const VkPrimitiveTopology topology, const Vec4 &offset, const float slope)
{
    const float p  = 1.0f;
    const float hp = 0.5f;
    const float z  = 0.0f;
    const float w  = 1.0f;

    std::vector<Vec4> vertices;

    // We're setting adjacent vertices to zero where needed, as we don't use them in meaningful way.

    switch (topology)
    {
    case VK_PRIMITIVE_TOPOLOGY_POINT_LIST:
        vertices.push_back(offset + Vec4(0.0f, 0.0f, slope / 2.0f + z, w));
        vertices.push_back(offset + Vec4(-hp, -hp, z, w));
        vertices.push_back(offset + Vec4(hp, -hp, slope + z, w));
        vertices.push_back(offset + Vec4(-hp, hp, z, w));
        vertices.push_back(offset + Vec4(hp, hp, slope + z, w));
        break;

    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST:
        vertices.push_back(offset + Vec4(-p, -p, z, w));
        vertices.push_back(offset + Vec4(p, p, slope + z, w)); // line 0
        vertices.push_back(offset + Vec4(p, p, slope + z, w));
        vertices.push_back(offset + Vec4(p, -p, slope + z, w)); // line 1
        vertices.push_back(offset + Vec4(p, -p, slope + z, w));
        vertices.push_back(offset + Vec4(-p, p, z, w)); // line 2
        break;

    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY:
        vertices.push_back(Vec4());
        vertices.push_back(offset + Vec4(-p, -p, z, w));
        vertices.push_back(offset + Vec4(p, p, slope + z, w)); // line 0
        vertices.push_back(Vec4());
        vertices.push_back(Vec4());
        vertices.push_back(offset + Vec4(p, p, slope + z, w));
        vertices.push_back(offset + Vec4(p, -p, slope + z, w)); // line 1
        vertices.push_back(Vec4());
        vertices.push_back(Vec4());
        vertices.push_back(offset + Vec4(p, -p, slope + z, w));
        vertices.push_back(offset + Vec4(-p, p, z, w)); // line 2
        vertices.push_back(Vec4());
        break;

    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP:
        vertices.push_back(offset + Vec4(-p, -p, z, w));
        vertices.push_back(offset + Vec4(p, p, slope + z, w));  // line 0
        vertices.push_back(offset + Vec4(p, -p, slope + z, w)); // line 1
        vertices.push_back(offset + Vec4(-p, p, z, w));         // line 2
        break;

    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY:
        vertices.push_back(Vec4());
        vertices.push_back(offset + Vec4(-p, -p, z, w));
        vertices.push_back(offset + Vec4(p, p, slope + z, w));  // line 0
        vertices.push_back(offset + Vec4(p, -p, slope + z, w)); // line 1
        vertices.push_back(offset + Vec4(-p, p, z, w));         // line 2
        vertices.push_back(Vec4());
        break;

    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST:
        vertices.push_back(offset + Vec4(p, -p, slope + z, w));
        vertices.push_back(offset + Vec4(-p, -p, z, w));
        vertices.push_back(offset + Vec4(-p, p, z, w)); // triangle 0
        vertices.push_back(offset + Vec4(-p, p, z, w));
        vertices.push_back(offset + Vec4(p, p, slope + z, w));
        vertices.push_back(offset + Vec4(p, -p, slope + z, w)); // triangle 1
        break;

    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY:
        vertices.push_back(offset + Vec4(p, -p, slope + z, w));
        vertices.push_back(Vec4());
        vertices.push_back(offset + Vec4(-p, -p, z, w));
        vertices.push_back(Vec4());
        vertices.push_back(offset + Vec4(-p, p, z, w)); // triangle 0
        vertices.push_back(Vec4());
        vertices.push_back(offset + Vec4(-p, p, z, w));
        vertices.push_back(Vec4());
        vertices.push_back(offset + Vec4(p, p, slope + z, w));
        vertices.push_back(Vec4());
        vertices.push_back(offset + Vec4(p, -p, slope + z, w)); // triangle 1
        vertices.push_back(Vec4());
        break;

    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP:
        vertices.push_back(offset + Vec4(-p, -p, z, w));
        vertices.push_back(offset + Vec4(-p, p, z, w));
        vertices.push_back(offset + Vec4(p, -p, slope + z, w)); // triangle 0
        vertices.push_back(offset + Vec4(p, p, slope + z, w));  // triangle 1
        break;

    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY:
        vertices.push_back(offset + Vec4(-p, -p, z, w));
        vertices.push_back(Vec4());
        vertices.push_back(offset + Vec4(-p, p, z, w));
        vertices.push_back(Vec4());
        vertices.push_back(offset + Vec4(p, -p, slope + z, w)); // triangle 0
        vertices.push_back(Vec4());
        vertices.push_back(offset + Vec4(p, p, slope + z, w)); // triangle 1
        vertices.push_back(Vec4());
        break;

    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN:
        vertices.push_back(offset + Vec4(p, -p, slope + z, w));
        vertices.push_back(offset + Vec4(-p, -p, z, w));
        vertices.push_back(offset + Vec4(-p, p, z, w));        // triangle 0
        vertices.push_back(offset + Vec4(p, p, slope + z, w)); // triangle 1
        break;

    case VK_PRIMITIVE_TOPOLOGY_PATCH_LIST:
        DE_ASSERT(0);
        break;

    default:
        DE_ASSERT(0);
        break;
    }
    return vertices;
}

bool inline isColorInRange(const Vec4 &color, const Vec4 &minColor, const Vec4 &maxColor)
{
    return (minColor.x() <= color.x() && color.x() <= maxColor.x()) &&
           (minColor.y() <= color.y() && color.y() <= maxColor.y()) &&
           (minColor.z() <= color.z() && color.z() <= maxColor.z()) &&
           (minColor.w() <= color.w() && color.w() <= maxColor.w());
}

//! Count pixels that match color within threshold, in the specified region.
int countPixels(const tcu::ConstPixelBufferAccess pixels, const IVec2 &regionOffset, const IVec2 &regionSize,
                const Vec4 &color, const Vec4 &colorThreshold)
{
    const Vec4 minColor = color - colorThreshold;
    const Vec4 maxColor = color + colorThreshold;
    const int xEnd      = regionOffset.x() + regionSize.x();
    const int yEnd      = regionOffset.y() + regionSize.y();
    int numPixels       = 0;

    DE_ASSERT(xEnd <= pixels.getWidth());
    DE_ASSERT(yEnd <= pixels.getHeight());

    for (int y = regionOffset.y(); y < yEnd; ++y)
        for (int x = regionOffset.x(); x < xEnd; ++x)
        {
            if (isColorInRange(pixels.getPixel(x, y), minColor, maxColor))
                ++numPixels;
        }

    return numPixels;
}

int countPixels(const tcu::ConstPixelBufferAccess pixels, const Vec4 &color, const Vec4 &colorThreshold)
{
    return countPixels(pixels, IVec2(), IVec2(pixels.getWidth(), pixels.getHeight()), color, colorThreshold);
}

//! Check for correct cull and clip distance values. Middle bar should contain clip distance with linear values between 0 and 1. Cull distance is always 0.5 when enabled.
bool checkFragColors(const tcu::ConstPixelBufferAccess pixels, IVec2 clipRegion, int barIdx, bool hasCullDistance)
{
    for (int y = 0; y < pixels.getHeight(); ++y)
        for (int x = 0; x < pixels.getWidth(); ++x)
        {
            if (x < clipRegion.x() && y < clipRegion.y())
                continue;

            const tcu::Vec4 color = pixels.getPixel(x, y);
            const int barWidth    = pixels.getWidth() / 8;
            const bool insideBar  = x >= barWidth * barIdx && x < barWidth * (barIdx + 1);
            const float expectedClipDistance =
                insideBar ? (((((float)y + 0.5f) / (float)pixels.getHeight()) - 0.5f) * 2.0f) : 0.0f;
            float expectedCullDistance = 0.5f;
            const float clipDistance   = color.y();
            const float cullDistance   = color.z();
            const float height         = (float)pixels.getHeight();

            if (hasCullDistance)
            {
                /* Linear interpolation of the cull distance.
                 * Remember there are precision errors due to 8-bit UNORM, but they should fall inside 0.01f threshold.
                 *
                 * Notes about the results:
                 * - linear interpolation of gl_CullDistance[i] = [0.0f, 0.5f]. Correct.
                 * - Constant value:
                 *   + 0.1f: value written by vertex shader when there are other geometry-related shaders. It means the value was not overriden. Failure.
                 *   + 0.2f: value written by tessc shader when cull distance value from vertex is not 0.1f. Failure.
                 *   + 0.3f: value written by tessc shader when cull distance value from vertex is 0.1f and there is geometry shader. Failure.
                 *   + 0.4f: value written by geometry shader when cull distance is not either 0.1f (if no tess is present) or 0.3f (tess present). Failure.
                 */
                if (y >= (pixels.getHeight() / 2))
                    expectedCullDistance = expectedCullDistance * (1.0f + (2.0f * (float)y) - height) / height;
                else
                    expectedCullDistance = 0.0f;
            }

            if (fabs(clipDistance - expectedClipDistance) > 0.01f)
                return false;
            if (hasCullDistance && fabs(cullDistance - expectedCullDistance) > 0.01f)
                return false;
        }

    return true;
}

std::vector<VulkanShader> getShaderVector(vk::BinaryCollection &bc)
{
    return {{VK_SHADER_STAGE_VERTEX_BIT, bc.get("vert")}, {VK_SHADER_STAGE_FRAGMENT_BIT, bc.get("frag")}};
}

//! Clipping against the default clip volume.
namespace ClipVolume
{

//! Used by wide lines test.
enum LineOrientation
{
    LINE_ORIENTATION_AXIS_ALIGNED,
    LINE_ORIENTATION_DIAGONAL,
};

const VkPointClippingBehavior invalidClippingBehavior = VK_POINT_CLIPPING_BEHAVIOR_LAST;

VkPointClippingBehavior getClippingBehavior(const InstanceInterface &vk, VkPhysicalDevice physicalDevice)
{
    VkPhysicalDevicePointClippingProperties behaviorProperties = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_POINT_CLIPPING_PROPERTIES, // VkStructureType                sType
        nullptr,                                                     // void*                        pNext
        invalidClippingBehavior                                      // VkPointClippingBehavior    pointClippingBehavior
    };
    VkPhysicalDeviceProperties2 properties2;

    DE_ASSERT(getPointClippingBehaviorName(invalidClippingBehavior) == nullptr);

    std::memset(&properties2, 0, sizeof(properties2));

    properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties2.pNext = &behaviorProperties;

    vk.getPhysicalDeviceProperties2(physicalDevice, &properties2);

    return behaviorProperties.pointClippingBehavior;
}

void addSimplePrograms(SourceCollections &programCollection, const float pointSize = 0.0f)
{
    // Vertex shader
    {
        const bool usePointSize = pointSize > 0.0f;

        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) in vec4 v_position;\n"
            << "\n"
            << "out gl_PerVertex {\n"
            << "    vec4  gl_Position;\n"
            << (usePointSize ? "    float gl_PointSize;\n" : "") << "};\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    gl_Position = v_position;\n"
            << (usePointSize ? "    gl_PointSize = " + de::floatToString(pointSize, 1) + ";\n" : "") << "}\n";

        programCollection.glslSources.add("vert") << glu::VertexSource(src.str());
    }

    // Fragment shader
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) out vec4 o_color;\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    o_color = vec4(1.0, gl_FragCoord.z, 0.0, 1.0);\n"
            << "}\n";

        programCollection.glslSources.add("frag") << glu::FragmentSource(src.str());
    }
}

void initPrograms(SourceCollections &programCollection, const VkPrimitiveTopology topology)
{
    const float pointSize = (topology == VK_PRIMITIVE_TOPOLOGY_POINT_LIST ? 1.0f : 0.0f);
    addSimplePrograms(programCollection, pointSize);
}

void initPrograms(SourceCollections &programCollection, const LineOrientation lineOrientation)
{
    DE_UNREF(lineOrientation);
    addSimplePrograms(programCollection);
}

void initProgramsPointSize(SourceCollections &programCollection)
{
    addSimplePrograms(programCollection, 0.75f * static_cast<float>(RENDER_SIZE));
}

void primitivesInsideOutsideCheckSupport(Context &context, const VkPrimitiveTopology topology)
{
    switch (topology)
    {
    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY:
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY:
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY:
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY:
        requireFeatures(context.getInstanceInterface(), context.getPhysicalDevice(), FEATURE_GEOMETRY_SHADER);
        break;

    default:
        break;
    }
}

//! Primitives fully inside the clip volume.
tcu::TestStatus testPrimitivesInside(Context &context, const VkPrimitiveTopology topology)
{
    int minExpectedBlackPixels = 0;

    switch (topology)
    {
    case VK_PRIMITIVE_TOPOLOGY_POINT_LIST:
        // We draw only 5 points.
        minExpectedBlackPixels = NUM_RENDER_PIXELS - 5;
        break;

    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY:
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY:
    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST:
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP:
        // Allow for some error.
        minExpectedBlackPixels = NUM_RENDER_PIXELS - 3 * RENDER_SIZE;
        break;

    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY:
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY:
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST:
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP:
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN:
        // All render area should be covered.
        minExpectedBlackPixels = 0;
        break;

    default:
        DE_ASSERT(0);
        break;
    }

    const auto shaders = getShaderVector(context.getBinaryCollection());
    tcu::TestLog &log  = context.getTestContext().getLog();
    int numPassed      = 0;

    static const struct
    {
        const char *const desc;
        float zPos;
    } cases[] = {
        {
            "Draw primitives at near clipping plane, z = 0.0",
            0.0f,
        },
        {
            "Draw primitives at z = 0.5",
            0.5f,
        },
        {
            "Draw primitives at far clipping plane, z = 1.0",
            1.0f,
        },
    };

    for (int caseNdx = 0; caseNdx < DE_LENGTH_OF_ARRAY(cases); ++caseNdx)
    {
        log << tcu::TestLog::Message << cases[caseNdx].desc << tcu::TestLog::EndMessage;

        const std::vector<Vec4> vertices = genVertices(topology, Vec4(0.0f, 0.0f, cases[caseNdx].zPos, 0.0f), 0.0f);
        FrameBufferState framebufferState(RENDER_SIZE, RENDER_SIZE);
        PipelineState pipelineState(context.getDeviceProperties().limits.subPixelPrecisionBits);
        DrawCallData drawCallData(topology, vertices);
        VulkanProgram vulkanProgram(shaders);

        VulkanDrawContext drawContext(context, framebufferState);
        drawContext.registerDrawObject(pipelineState, vulkanProgram, drawCallData);
        drawContext.draw();

        const int numBlackPixels = countPixels(drawContext.getColorPixels(), Vec4(0.0f, 0.0f, 0.0f, 1.0f), Vec4());
        if (numBlackPixels >= minExpectedBlackPixels)
            ++numPassed;
    }

    return (numPassed == DE_LENGTH_OF_ARRAY(cases) ? tcu::TestStatus::pass("OK") :
                                                     tcu::TestStatus::fail("Rendered image(s) are incorrect"));
}

//! Primitives fully outside the clip volume.
tcu::TestStatus testPrimitivesOutside(Context &context, const VkPrimitiveTopology topology)
{
    const auto shaders = getShaderVector(context.getBinaryCollection());
    tcu::TestLog &log  = context.getTestContext().getLog();
    int numPassed      = 0;

    static const struct
    {
        const char *const desc;
        float zPos;
    } cases[] = {
        {
            "Draw primitives in front of the near clipping plane, z < 0.0",
            -0.5f,
        },
        {
            "Draw primitives behind the far clipping plane, z > 1.0",
            1.5f,
        },
    };

    log << tcu::TestLog::Message << "Drawing primitives outside the clip volume. Expecting an empty image."
        << tcu::TestLog::EndMessage;

    for (int caseNdx = 0; caseNdx < DE_LENGTH_OF_ARRAY(cases); ++caseNdx)
    {
        log << tcu::TestLog::Message << cases[caseNdx].desc << tcu::TestLog::EndMessage;

        const std::vector<Vec4> vertices = genVertices(topology, Vec4(0.0f, 0.0f, cases[caseNdx].zPos, 0.0f), 0.0f);
        FrameBufferState framebufferState(RENDER_SIZE, RENDER_SIZE);
        PipelineState pipelineState(context.getDeviceProperties().limits.subPixelPrecisionBits);
        DrawCallData drawCallData(topology, vertices);
        VulkanProgram vulkanProgram(shaders);

        VulkanDrawContext drawContext(context, framebufferState);
        drawContext.registerDrawObject(pipelineState, vulkanProgram, drawCallData);
        drawContext.draw();

        // All pixels must be black -- nothing is drawn.
        const int numBlackPixels = countPixels(drawContext.getColorPixels(), Vec4(0.0f, 0.0f, 0.0f, 1.0f), Vec4());
        if (numBlackPixels == NUM_RENDER_PIXELS)
            ++numPassed;
    }

    return (numPassed == DE_LENGTH_OF_ARRAY(cases) ? tcu::TestStatus::pass("OK") :
                                                     tcu::TestStatus::fail("Rendered image(s) are incorrect"));
}

void primitivesDepthClampCheckSupport(Context &context, const VkPrimitiveTopology)
{
    requireFeatures(context.getInstanceInterface(), context.getPhysicalDevice(), FEATURE_DEPTH_CLAMP);
}

//! Primitives partially outside the clip volume, but depth clamped
tcu::TestStatus testPrimitivesDepthClamp(Context &context, const VkPrimitiveTopology topology)
{
    const auto shaders     = getShaderVector(context.getBinaryCollection());
    const int numCases     = 4;
    const IVec2 regionSize = IVec2(RENDER_SIZE / 2, RENDER_SIZE); //! size of the clamped region
    const int regionPixels = regionSize.x() * regionSize.y();
    tcu::TestLog &log      = context.getTestContext().getLog();
    int numPassed          = 0;

    static const struct
    {
        const char *const desc;
        float zPos;
        bool depthClampEnable;
        IVec2 regionOffset;
        Vec4 color;
    } cases[numCases] = {
        {"Draw primitives intersecting the near clipping plane, depth clamp disabled", -0.5f, false, IVec2(0, 0),
         Vec4(0.0f, 0.0f, 0.0f, 1.0f)},
        {"Draw primitives intersecting the near clipping plane, depth clamp enabled", -0.5f, true, IVec2(0, 0),
         Vec4(1.0f, 0.0f, 0.0f, 1.0f)},
        {"Draw primitives intersecting the far clipping plane, depth clamp disabled", 0.5f, false,
         IVec2(RENDER_SIZE / 2, 0), Vec4(0.0f, 0.0f, 0.0f, 1.0f)},
        {"Draw primitives intersecting the far clipping plane, depth clamp enabled", 0.5f, true,
         IVec2(RENDER_SIZE / 2, 0), Vec4(1.0f, 1.0f, 0.0f, 1.0f)},
    };

    // Per case minimum number of colored pixels.
    int caseMinPixels[numCases] = {0, 0, 0, 0};

    switch (topology)
    {
    case VK_PRIMITIVE_TOPOLOGY_POINT_LIST:
        caseMinPixels[0] = caseMinPixels[2] = regionPixels - 1;
        caseMinPixels[1] = caseMinPixels[3] = 2;
        break;

    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY:
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY:
        requireFeatures(context.getInstanceInterface(), context.getPhysicalDevice(), FEATURE_GEOMETRY_SHADER);
        // Fallthrough
    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST:
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP:
        caseMinPixels[0] = regionPixels;
        caseMinPixels[1] = RENDER_SIZE - 2;
        caseMinPixels[2] = regionPixels;
        caseMinPixels[3] = 2 * (RENDER_SIZE - 2);
        break;

    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY:
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY:
        requireFeatures(context.getInstanceInterface(), context.getPhysicalDevice(), FEATURE_GEOMETRY_SHADER);
        // Fallthrough
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST:
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP:
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN:
        caseMinPixels[0] = caseMinPixels[1] = caseMinPixels[2] = caseMinPixels[3] = regionPixels;
        break;

    default:
        DE_ASSERT(0);
        break;
    }

    for (int caseNdx = 0; caseNdx < numCases; ++caseNdx)
    {
        log << tcu::TestLog::Message << cases[caseNdx].desc << tcu::TestLog::EndMessage;

        const std::vector<Vec4> vertices = genVertices(topology, Vec4(0.0f, 0.0f, cases[caseNdx].zPos, 0.0f), 1.0f);
        FrameBufferState framebufferState(RENDER_SIZE, RENDER_SIZE);
        PipelineState pipelineState(context.getDeviceProperties().limits.subPixelPrecisionBits);
        pipelineState.depthClampEnable = cases[caseNdx].depthClampEnable;
        DrawCallData drawCallData(topology, vertices);
        VulkanProgram vulkanProgram(shaders);

        VulkanDrawContext drawContext(context, framebufferState);
        drawContext.registerDrawObject(pipelineState, vulkanProgram, drawCallData);
        drawContext.draw();

        const int numPixels = countPixels(drawContext.getColorPixels(), cases[caseNdx].regionOffset, regionSize,
                                          cases[caseNdx].color, Vec4());

        if (numPixels >= caseMinPixels[caseNdx])
            ++numPassed;
    }

    return (numPassed == numCases ? tcu::TestStatus::pass("OK") :
                                    tcu::TestStatus::fail("Rendered image(s) are incorrect"));
}

void primitivesDepthClipCheckSupport(Context &context, const VkPrimitiveTopology)
{
    if (!context.getDepthClipEnableFeaturesEXT().depthClipEnable)
        throw tcu::NotSupportedError("VK_EXT_depth_clip_enable not supported");
}

//! Primitives partially outside the clip volume, but depth clipped with explicit depth clip control
tcu::TestStatus testPrimitivesDepthClip(Context &context, const VkPrimitiveTopology topology)
{
    const auto shaders     = getShaderVector(context.getBinaryCollection());
    const int numCases     = 4;
    const IVec2 regionSize = IVec2(RENDER_SIZE / 2, RENDER_SIZE); //! size of the clamped region
    const int regionPixels = regionSize.x() * regionSize.y();
    tcu::TestLog &log      = context.getTestContext().getLog();
    int numPassed          = 0;

    static const struct
    {
        const char *const desc;
        float zPos;
        bool depthClipEnable;
        IVec2 regionOffset;
        Vec4 color;
    } cases[numCases] = {
        {"Draw primitives intersecting the near clipping plane, depth clip enabled", -0.5f, true, IVec2(0, 0),
         Vec4(0.0f, 0.0f, 0.0f, 1.0f)},
        {"Draw primitives intersecting the near clipping plane, depth clip disabled", -0.5f, false, IVec2(0, 0),
         Vec4(1.0f, 0.0f, 0.0f, 1.0f)},
        {"Draw primitives intersecting the far clipping plane, depth clip enabled", 0.5f, true,
         IVec2(RENDER_SIZE / 2, 0), Vec4(0.0f, 0.0f, 0.0f, 1.0f)},
        {"Draw primitives intersecting the far clipping plane, depth clip disabled", 0.5f, false,
         IVec2(RENDER_SIZE / 2, 0), Vec4(1.0f, 1.0f, 0.0f, 1.0f)},
    };

    // Per case minimum number of colored pixels.
    int caseMinPixels[numCases] = {0, 0, 0, 0};

    switch (topology)
    {
    case VK_PRIMITIVE_TOPOLOGY_POINT_LIST:
        caseMinPixels[0] = caseMinPixels[2] = regionPixels - 1;
        caseMinPixels[1] = caseMinPixels[3] = 2;
        break;

    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY:
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY:
        requireFeatures(context.getInstanceInterface(), context.getPhysicalDevice(), FEATURE_GEOMETRY_SHADER);
        // Fallthrough
    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST:
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP:
        caseMinPixels[0] = regionPixels;
        caseMinPixels[1] = RENDER_SIZE - 2;
        caseMinPixels[2] = regionPixels;
        caseMinPixels[3] = 2 * (RENDER_SIZE - 2);
        break;

    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY:
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY:
        requireFeatures(context.getInstanceInterface(), context.getPhysicalDevice(), FEATURE_GEOMETRY_SHADER);
        // Fallthrough
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST:
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP:
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN:
        caseMinPixels[0] = caseMinPixels[1] = caseMinPixels[2] = caseMinPixels[3] = regionPixels;
        break;

    default:
        DE_ASSERT(0);
        break;
    }

    // Test depth clip with depth clamp disabled.
    numPassed = 0;
    for (int caseNdx = 0; caseNdx < numCases; ++caseNdx)
    {
        log << tcu::TestLog::Message << cases[caseNdx].desc << tcu::TestLog::EndMessage;

        const std::vector<Vec4> vertices = genVertices(topology, Vec4(0.0f, 0.0f, cases[caseNdx].zPos, 0.0f), 1.0f);
        FrameBufferState framebufferState(RENDER_SIZE, RENDER_SIZE);
        PipelineState pipelineState(context.getDeviceProperties().limits.subPixelPrecisionBits);
        pipelineState.depthClampEnable        = false;
        pipelineState.explicitDepthClipEnable = true;
        pipelineState.depthClipEnable         = cases[caseNdx].depthClipEnable;
        DrawCallData drawCallData(topology, vertices);
        VulkanProgram vulkanProgram(shaders);

        VulkanDrawContext drawContext(context, framebufferState);
        drawContext.registerDrawObject(pipelineState, vulkanProgram, drawCallData);
        drawContext.draw();

        const int numPixels = countPixels(drawContext.getColorPixels(), cases[caseNdx].regionOffset, regionSize,
                                          cases[caseNdx].color, Vec4());

        if (numPixels >= caseMinPixels[caseNdx])
            ++numPassed;
    }

#ifdef CTS_USES_VULKANSC
    if (context.getTestContext().getCommandLine().isSubProcess())
#endif // CTS_USES_VULKANSC
    {
        if (numPassed < numCases)
            return tcu::TestStatus::fail("Rendered image(s) are incorrect (depth clip with depth clamp disabled)");
    }

    // Test depth clip with depth clamp enabled.
    numPassed = 0;
    if (getPhysicalDeviceFeatures(context.getInstanceInterface(), context.getPhysicalDevice()).depthClamp)
    {
        for (int caseNdx = 0; caseNdx < numCases; ++caseNdx)
        {
            log << tcu::TestLog::Message << cases[caseNdx].desc << tcu::TestLog::EndMessage;

            const std::vector<Vec4> vertices = genVertices(topology, Vec4(0.0f, 0.0f, cases[caseNdx].zPos, 0.0f), 1.0f);
            FrameBufferState framebufferState(RENDER_SIZE, RENDER_SIZE);
            PipelineState pipelineState(context.getDeviceProperties().limits.subPixelPrecisionBits);
            pipelineState.depthClampEnable        = true;
            pipelineState.explicitDepthClipEnable = true;
            pipelineState.depthClipEnable         = cases[caseNdx].depthClipEnable;
            DrawCallData drawCallData(topology, vertices);
            VulkanProgram vulkanProgram(shaders);

            VulkanDrawContext drawContext(context, framebufferState);
            drawContext.registerDrawObject(pipelineState, vulkanProgram, drawCallData);
            drawContext.draw();

            const int numPixels = countPixels(drawContext.getColorPixels(), cases[caseNdx].regionOffset, regionSize,
                                              cases[caseNdx].color, Vec4());

            if (numPixels >= caseMinPixels[caseNdx])
                ++numPassed;
        }

        if (numPassed < numCases)
            return tcu::TestStatus::fail("Rendered image(s) are incorrect (depth clip with depth clamp enabled)");
    }

    return tcu::TestStatus::pass("OK");
}

void largePointsCheckSupport(Context &context)
{
    requireFeatures(context.getInstanceInterface(), context.getPhysicalDevice(), FEATURE_LARGE_POINTS);
}

//! Large point clipping
//! Spec: If the primitive under consideration is a point, then clipping passes it unchanged if it lies within the clip volume;
//!       otherwise, it is discarded.
tcu::TestStatus testLargePoints(Context &context)
{
    bool pointClippingOutside = true;

    if (context.isDeviceFunctionalitySupported("VK_KHR_maintenance2"))
    {
        VkPointClippingBehavior clippingBehavior =
            getClippingBehavior(context.getInstanceInterface(), context.getPhysicalDevice());

        switch (clippingBehavior)
        {
        case VK_POINT_CLIPPING_BEHAVIOR_ALL_CLIP_PLANES:
            pointClippingOutside = true;
            break;
        case VK_POINT_CLIPPING_BEHAVIOR_USER_CLIP_PLANES_ONLY:
            pointClippingOutside = false;
            break;
        case invalidClippingBehavior:
            TCU_FAIL("Clipping behavior read failure"); // Does not fall through
        default:
        {
            TCU_FAIL("Unexpected clipping behavior reported");
        }
        }
    }

    const auto shaders = getShaderVector(context.getBinaryCollection());

    const float delta = 0.1f; // much smaller than the point size
    const float p     = 1.0f + delta;
    std::vector<Vec4> vertices{
        {-p, -p, 0.1f, 1.0f},   //
        {-p, p, 0.2f, 1.0f},    //
        {p, p, 0.4f, 1.0f},     //
        {p, -p, 0.6f, 1.0f},    //
        {0.0f, -p, 0.8f, 1.0f}, //
        {p, 0.0f, 0.7f, 1.0f},  //
        {0.0f, p, 0.5f, 1.0f},  //
        {-p, 0.0f, 0.3f, 1.0f}, //
    };

    tcu::TestLog &log = context.getTestContext().getLog();

    log << tcu::TestLog::Message
        << "Drawing several large points just outside the clip volume. Expecting an empty image or all points rendered."
        << tcu::TestLog::EndMessage;

    FrameBufferState framebufferState(RENDER_SIZE, RENDER_SIZE);
    PipelineState pipelineState(context.getDeviceProperties().limits.subPixelPrecisionBits);
    DrawCallData drawCallData(VK_PRIMITIVE_TOPOLOGY_POINT_LIST, vertices);
    VulkanProgram vulkanProgram(shaders);

    VulkanDrawContext drawContext(context, framebufferState);
    drawContext.registerDrawObject(pipelineState, vulkanProgram, drawCallData);
    drawContext.draw();

    // Popful case: All pixels must be black -- nothing is drawn.
    const int numBlackPixels = countPixels(drawContext.getColorPixels(), Vec4(0.0f, 0.0f, 0.0f, 1.0f), Vec4());
    bool result              = false;

    // Pop-free case: All points must be rendered.
    bool allPointsRendered = true;
    for (std::vector<Vec4>::iterator i = vertices.begin(); i != vertices.end(); ++i)
    {
        if (countPixels(drawContext.getColorPixels(), Vec4(1.0f, i->z(), 0.0f, 1.0f), Vec4(0.01f)) == 0)
            allPointsRendered = false;
    }

    if (pointClippingOutside)
    {
        result = (numBlackPixels == NUM_RENDER_PIXELS || allPointsRendered);
    }
    else
    {
        // Rendering pixels without clipping: all points should be drawn.
        result = (allPointsRendered == true);
    }

    return (result ? tcu::TestStatus::pass("OK") : tcu::TestStatus::fail("Rendered image(s) are incorrect"));
}

class WideLineVertexShader : public rr::VertexShader
{
public:
    WideLineVertexShader(void) : rr::VertexShader(1, 1)
    {
        m_inputs[0].type  = rr::GENERICVECTYPE_FLOAT;
        m_outputs[0].type = rr::GENERICVECTYPE_FLOAT;
    }

    virtual ~WideLineVertexShader() = default;

    void shadeVertices(const rr::VertexAttrib *inputs, rr::VertexPacket *const *packets, const int numPackets) const
    {
        for (int packetNdx = 0; packetNdx < numPackets; ++packetNdx)
        {
            const tcu::Vec4 position =
                rr::readVertexAttribFloat(inputs[0], packets[packetNdx]->instanceNdx, packets[packetNdx]->vertexNdx);

            packets[packetNdx]->position   = position;
            packets[packetNdx]->outputs[0] = position;
        }
    }
};

class WideLineFragmentShader : public rr::FragmentShader
{
public:
    WideLineFragmentShader(void) : rr::FragmentShader(1, 1)
    {
        m_inputs[0].type  = rr::GENERICVECTYPE_FLOAT;
        m_outputs[0].type = rr::GENERICVECTYPE_FLOAT;
    }

    virtual ~WideLineFragmentShader() = default;

    void shadeFragments(rr::FragmentPacket *packets, const int numPackets,
                        const rr::FragmentShadingContext &context) const
    {
        for (int packetNdx = 0; packetNdx < numPackets; ++packetNdx)
        {
            for (int fragNdx = 0; fragNdx < rr::NUM_FRAGMENTS_PER_PACKET; ++fragNdx)
            {
                const float depth = rr::readVarying<float>(packets[packetNdx], context, 0, fragNdx).z();
                rr::writeFragmentOutput(context, packetNdx, fragNdx, 0, tcu::Vec4(1.0f, depth, 0.0f, 1.0f));
            }
        }
    }
};

void wideLinesCheckSupport(Context &context, const LineOrientation)
{
    requireFeatures(context.getInstanceInterface(), context.getPhysicalDevice(), FEATURE_WIDE_LINES);
}

//! Wide line clipping
tcu::TestStatus testWideLines(Context &context, const LineOrientation lineOrientation)
{
    const auto shaders = getShaderVector(context.getBinaryCollection());
    const float delta  = 0.1f; // much smaller than the line width

    std::vector<Vec4> vertices;
    if (lineOrientation == LINE_ORIENTATION_AXIS_ALIGNED)
    {
        // Axis-aligned lines just outside the clip volume.
        const float p = 1.0f + delta;
        const float q = 0.9f;

        vertices = {{-p, -q, 0.1f, 1.0f},  //
                    {-p, q, 0.9f, 1.0f},   // line 0
                    {-q, p, 0.1f, 1.0f},   //
                    {q, p, 0.9f, 1.0f},    // line 1
                    {p, q, 0.1f, 1.0f},    //
                    {p, -q, 0.9f, 1.0f},   // line 2
                    {q, -p, 0.1f, 1.0f},   //
                    {-q, -p, 0.9f, 1.0f}}; // line 3
    }
    else if (lineOrientation == LINE_ORIENTATION_DIAGONAL)
    {
        // Diagonal lines just outside the clip volume.
        const float p = 2.0f + delta;

        vertices = {{-p, 0.0f, 0.1f, 1.0f},  //
                    {0.0f, -p, 0.9f, 1.0f},  // line 0
                    {0.0f, -p, 0.1f, 1.0f},  //
                    {p, 0.0f, 0.9f, 1.0f},   // line 1
                    {p, 0.0f, 0.1f, 1.0f},   //
                    {0.0f, p, 0.9f, 1.0f},   // line 2
                    {0.0f, p, 0.1f, 1.0f},   //
                    {-p, 0.0f, 0.9f, 1.0f}}; // line 3
    }
    else
        DE_ASSERT(0);

    const VkPhysicalDeviceLimits limits =
        getPhysicalDeviceProperties(context.getInstanceInterface(), context.getPhysicalDevice()).limits;

    const float lineWidth  = std::min(static_cast<float>(RENDER_SIZE), limits.lineWidthRange[1]);
    const bool strictLines = limits.strictLines;
    tcu::TestLog &log      = context.getTestContext().getLog();

    log << tcu::TestLog::Message
        << "Drawing several wide lines just outside the clip volume. Expecting an empty image or all lines rendered."
        << tcu::TestLog::EndMessage << tcu::TestLog::Message << "Line width is " << lineWidth << "."
        << tcu::TestLog::EndMessage << tcu::TestLog::Message << "strictLines is "
        << (strictLines ? "VK_TRUE." : "VK_FALSE.") << tcu::TestLog::EndMessage;

    FrameBufferState framebufferState(RENDER_SIZE, RENDER_SIZE);
    PipelineState pipelineState(context.getDeviceProperties().limits.subPixelPrecisionBits);
    DrawCallData drawCallData(VK_PRIMITIVE_TOPOLOGY_LINE_LIST, vertices);
    VulkanProgram vulkanProgram(shaders);

    VulkanDrawContext drawContext(context, framebufferState);
    drawContext.registerDrawObject(pipelineState, vulkanProgram, drawCallData);
    drawContext.draw();

    // Popful case: All pixels must be black -- nothing is drawn.
    if (countPixels(drawContext.getColorPixels(), Vec4(0.0f, 0.0f, 0.0f, 1.0f), Vec4()) == NUM_RENDER_PIXELS)
    {
        return tcu::TestStatus::pass("OK");
    }
    // Pop-free case: All lines must be rendered.
    else
    {
        const float halfWidth = lineWidth / float(RENDER_SIZE);
        std::vector<Vec4> refVertices;

        // Create reference primitives
        for (uint32_t lineNdx = 0u; lineNdx < (uint32_t)vertices.size() / 2u; lineNdx++)
        {
            const uint32_t vertexNdx0 = 2 * lineNdx;
            const uint32_t vertexNdx1 = 2 * lineNdx + 1;

            const bool xMajorAxis = deFloatAbs(vertices[vertexNdx1].x() - vertices[vertexNdx0].x()) >=
                                    deFloatAbs(vertices[vertexNdx1].y() - vertices[vertexNdx0].y());
            const tcu::Vec2 lineDir = tcu::normalize(tcu::Vec2(vertices[vertexNdx1].x() - vertices[vertexNdx0].x(),
                                                               vertices[vertexNdx1].y() - vertices[vertexNdx0].y()));
            const tcu::Vec4 lineNormalDir =
                (strictLines) ? tcu::Vec4(lineDir.y(), -lineDir.x(), 0.0f,
                                          0.0f) // Line caps are perpendicular to the direction of the line segment.
                :
                (xMajorAxis) ? tcu::Vec4(0.0f, 1.0f, 0.0f, 0.0f) :
                               tcu::Vec4(1.0f, 0.0f, 0.0f, 0.0f); // Line caps are aligned to the minor axis

            const tcu::Vec4 wideLineVertices[] = {tcu::Vec4(vertices[vertexNdx0] + lineNormalDir * halfWidth),
                                                  tcu::Vec4(vertices[vertexNdx0] - lineNormalDir * halfWidth),
                                                  tcu::Vec4(vertices[vertexNdx1] - lineNormalDir * halfWidth),
                                                  tcu::Vec4(vertices[vertexNdx1] + lineNormalDir * halfWidth)};

            // 1st triangle
            refVertices.push_back(wideLineVertices[0]);
            refVertices.push_back(wideLineVertices[1]);
            refVertices.push_back(wideLineVertices[2]);

            // 2nd triangle
            refVertices.push_back(wideLineVertices[0]);
            refVertices.push_back(wideLineVertices[2]);
            refVertices.push_back(wideLineVertices[3]);
        }

        std::shared_ptr<rr::VertexShader> vertexShader     = std::make_shared<WideLineVertexShader>();
        std::shared_ptr<rr::FragmentShader> fragmentShader = std::make_shared<WideLineFragmentShader>();

        // Draw wide line was two triangles
        DrawCallData refCallData(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, refVertices);

        ReferenceDrawContext refDrawContext(framebufferState);
        refDrawContext.registerDrawObject(pipelineState, vertexShader, fragmentShader, refCallData);
        refDrawContext.draw();

        if (tcu::intThresholdCompare(log, "Compare", "Result comparsion", refDrawContext.getColorPixels(),
                                     drawContext.getColorPixels(), tcu::UVec4(1), tcu::COMPARE_LOG_ON_ERROR))
            return tcu::TestStatus::pass("OK");
    }

    return tcu::TestStatus::fail("Rendered image(s) are incorrect");
}

} // namespace ClipVolume

namespace ClipDistance
{

struct CaseDefinition
{
    const VkPrimitiveTopology topology;
    const bool dynamicIndexing;
    const bool enableTessellation;
    const bool enableGeometry;
    const int numClipDistances;
    const int numCullDistances;
    const bool readInFragmentShader;

    CaseDefinition(const VkPrimitiveTopology topology_, const int numClipDistances_, const int numCullDistances_,
                   const bool enableTessellation_, const bool enableGeometry_, const bool dynamicIndexing_,
                   const bool readInFragmentShader_)
        : topology(topology_)
        , dynamicIndexing(dynamicIndexing_)
        , enableTessellation(enableTessellation_)
        , enableGeometry(enableGeometry_)
        , numClipDistances(numClipDistances_)
        , numCullDistances(numCullDistances_)
        , readInFragmentShader(readInFragmentShader_)
    {
    }
};

void initPrograms(SourceCollections &programCollection, const CaseDefinition caseDef)
{
    DE_ASSERT(caseDef.numClipDistances + caseDef.numCullDistances <= MAX_COMBINED_CLIP_AND_CULL_DISTANCES);

    std::string perVertexBlock;
    {
        std::ostringstream str;
        str << "gl_PerVertex {\n"
            << "    vec4  gl_Position;\n";
        if (caseDef.numClipDistances > 0)
            str << "    float gl_ClipDistance[" << caseDef.numClipDistances << "];\n";
        if (caseDef.numCullDistances > 0)
            str << "    float gl_CullDistance[" << caseDef.numCullDistances << "];\n";
        str << "}";
        perVertexBlock = str.str();
    }

    // Vertex shader
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) in  vec4 v_position;\n"
            << "layout(location = 0) out vec4 out_color;\n"
            << "\n"
            << "out " << perVertexBlock << ";\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    gl_Position = v_position;\n"
            << "    out_color   = vec4(1.0, 0.5 * (v_position.x + 1.0), 0.0, 1.0);\n"
            << "\n"
            << "    const int barNdx = gl_VertexIndex / 6;\n";
        if (caseDef.dynamicIndexing)
        {
            if (caseDef.numClipDistances > 0)
                src << "    for (int i = 0; i < " << caseDef.numClipDistances << "; ++i)\n"
                    << "        gl_ClipDistance[i] = (barNdx == i ? v_position.y : 0.0);\n";
            if (caseDef.numCullDistances > 0)
            {
                src << "    for (int i = 0; i < " << caseDef.numCullDistances << "; ++i)\n";
                if (!caseDef.readInFragmentShader)
                {
                    src << "        gl_CullDistance[i] = (gl_Position.x >= 0.75f) ? -0.5f : 0.5f;\n";
                }
                else
                {
                    if (caseDef.enableTessellation || caseDef.enableGeometry)
                        src << "        gl_CullDistance[i] = 0.1f;\n";
                    else
                        src << "        gl_CullDistance[i] = (gl_Position.y < 0) ? -0.5f : 0.5f;\n";
                }
            }
        }
        else
        {
            for (int i = 0; i < caseDef.numClipDistances; ++i)
                src << "    gl_ClipDistance[" << i << "] = (barNdx == " << i << " ? v_position.y : 0.0);\n";

            for (int i = 0; i < caseDef.numCullDistances; ++i)
            {
                if (!caseDef.readInFragmentShader)
                {
                    src << "    gl_CullDistance[" << i << "] = (gl_Position.x >= 0.75f) ? -0.5f : 0.5f;\n";
                }
                else
                {
                    if (caseDef.enableTessellation || caseDef.enableGeometry)
                        src << "    gl_CullDistance[" << i << "] = 0.1f;\n";
                    else
                        src << "    gl_CullDistance[" << i << "] = (gl_Position.y < 0) ? -0.5f : 0.5f;\n";
                }
            }
        }
        src << "}\n";

        programCollection.glslSources.add("vert") << glu::VertexSource(src.str());
    }

    if (caseDef.enableTessellation)
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(vertices = " << NUM_PATCH_CONTROL_POINTS << ") out;\n"
            << "\n"
            << "layout(location = 0) in  vec4 in_color[];\n"
            << "layout(location = 0) out vec4 out_color[];\n"
            << "\n"
            << "in " << perVertexBlock << " gl_in[gl_MaxPatchVertices];\n"
            << "\n"
            << "out " << perVertexBlock << " gl_out[];\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    gl_TessLevelInner[0] = 1.0;\n"
            << "    gl_TessLevelInner[1] = 1.0;\n"
            << "\n"
            << "    gl_TessLevelOuter[0] = 1.0;\n"
            << "    gl_TessLevelOuter[1] = 1.0;\n"
            << "    gl_TessLevelOuter[2] = 1.0;\n"
            << "    gl_TessLevelOuter[3] = 1.0;\n"
            << "\n"
            << "    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;\n"
            << "    out_color[gl_InvocationID]          = in_color[gl_InvocationID];\n"
            << "\n";
        if (caseDef.dynamicIndexing)
        {
            if (caseDef.numClipDistances > 0)
                src << "    for (int i = 0; i < " << caseDef.numClipDistances << "; ++i)\n"
                    << "        gl_out[gl_InvocationID].gl_ClipDistance[i] = "
                       "gl_in[gl_InvocationID].gl_ClipDistance[i];\n";
            if (caseDef.numCullDistances > 0)
            {
                src << "    for (int i = 0; i < " << caseDef.numCullDistances << "; ++i)\n";
                src << "    {\n";
                if (!caseDef.readInFragmentShader)
                {
                    src << "    gl_out[gl_InvocationID].gl_CullDistance[i] = (gl_in[gl_InvocationID].gl_Position.x >= "
                           "0.75f) ? -0.5f : 0.5f;\n";
                }
                else
                {
                    src << "        gl_out[gl_InvocationID].gl_CullDistance[i] = "
                           "(gl_in[gl_InvocationID].gl_CullDistance[i] == 0.1f) ? ";
                    if (caseDef.enableGeometry)
                        src << "0.3f";
                    else
                        src << "((gl_in[gl_InvocationID].gl_Position.y < 0) ? -0.5f : 0.5f)";
                    src << " : 0.2f;\n";
                }
                src << "    }\n";
            }
        }
        else
        {
            for (int i = 0; i < caseDef.numClipDistances; ++i)
                src << "    gl_out[gl_InvocationID].gl_ClipDistance[" << i
                    << "] = gl_in[gl_InvocationID].gl_ClipDistance[" << i << "];\n";
            for (int i = 0; i < caseDef.numCullDistances; ++i)
            {
                if (!caseDef.readInFragmentShader)
                {
                    src << "    gl_out[gl_InvocationID].gl_CullDistance[" << i
                        << "] = (gl_in[gl_InvocationID].gl_Position.x >= 0.75f) ? -0.5f : 0.5f;\n";
                }
                else
                {
                    src << "    gl_out[gl_InvocationID].gl_CullDistance[" << i
                        << "] = (gl_in[gl_InvocationID].gl_CullDistance[" << i << "] == 0.1f) ? ";
                    if (caseDef.enableGeometry)
                        src << "0.3f";
                    else
                        src << "((gl_in[gl_InvocationID].gl_Position.y < 0) ? -0.5f : 0.5f)";
                    src << " : 0.2f;\n";
                }
            }
        }
        src << "}\n";

        programCollection.glslSources.add("tesc") << glu::TessellationControlSource(src.str());
    }

    if (caseDef.enableTessellation)
    {
        DE_ASSERT(NUM_PATCH_CONTROL_POINTS == 3); // assumed in shader code

        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(triangles, equal_spacing, ccw) in;\n"
            << "\n"
            << "layout(location = 0) in  vec4 in_color[];\n"
            << "layout(location = 0) out vec4 out_color;\n"
            << "\n"
            << "in " << perVertexBlock << " gl_in[gl_MaxPatchVertices];\n"
            << "\n"
            << "out " << perVertexBlock << ";\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    vec3 px     = gl_TessCoord.x * gl_in[0].gl_Position.xyz;\n"
            << "    vec3 py     = gl_TessCoord.y * gl_in[1].gl_Position.xyz;\n"
            << "    vec3 pz     = gl_TessCoord.z * gl_in[2].gl_Position.xyz;\n"
            << "    gl_Position = vec4(px + py + pz, 1.0);\n"
            << "    out_color   = (in_color[0] + in_color[1] + in_color[2]) / 3.0;\n"
            << "\n";
        if (caseDef.dynamicIndexing)
        {
            if (caseDef.numClipDistances > 0)
                src << "    for (int i = 0; i < " << caseDef.numClipDistances << "; ++i)\n"
                    << "        gl_ClipDistance[i] = gl_TessCoord.x * gl_in[0].gl_ClipDistance[i]\n"
                    << "                           + gl_TessCoord.y * gl_in[1].gl_ClipDistance[i]\n"
                    << "                           + gl_TessCoord.z * gl_in[2].gl_ClipDistance[i];\n";
            if (caseDef.numCullDistances > 0)
                src << "    for (int i = 0; i < " << caseDef.numCullDistances << "; ++i)\n"
                    << "        gl_CullDistance[i] = gl_TessCoord.x * gl_in[0].gl_CullDistance[i]\n"
                    << "                           + gl_TessCoord.y * gl_in[1].gl_CullDistance[i]\n"
                    << "                           + gl_TessCoord.z * gl_in[2].gl_CullDistance[i];\n";
        }
        else
        {
            for (int i = 0; i < caseDef.numClipDistances; ++i)
                src << "    gl_ClipDistance[" << i << "] = gl_TessCoord.x * gl_in[0].gl_ClipDistance[" << i << "]\n"
                    << "                       + gl_TessCoord.y * gl_in[1].gl_ClipDistance[" << i << "]\n"
                    << "                       + gl_TessCoord.z * gl_in[2].gl_ClipDistance[" << i << "];\n";
            for (int i = 0; i < caseDef.numCullDistances; ++i)
                src << "    gl_CullDistance[" << i << "] = gl_TessCoord.x * gl_in[0].gl_CullDistance[" << i << "]\n"
                    << "                       + gl_TessCoord.y * gl_in[1].gl_CullDistance[" << i << "]\n"
                    << "                       + gl_TessCoord.z * gl_in[2].gl_CullDistance[" << i << "];\n";
        }
        src << "}\n";

        programCollection.glslSources.add("tese") << glu::TessellationEvaluationSource(src.str());
    }

    if (caseDef.enableGeometry)
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(triangles) in;\n"
            << "layout(triangle_strip, max_vertices = 3) out;\n"
            << "\n"
            << "layout(location = 0) in  vec4 in_color[];\n"
            << "layout(location = 0) out vec4 out_color;\n"
            << "\n"
            << "in " << perVertexBlock << " gl_in[];\n"
            << "\n"
            << "out " << perVertexBlock << ";\n"
            << "\n"
            << "void main (void)\n"
            << "{\n";
        for (int vertNdx = 0; vertNdx < 3; ++vertNdx)
        {
            if (vertNdx > 0)
                src << "\n";
            src << "    gl_Position = gl_in[" << vertNdx << "].gl_Position;\n"
                << "    out_color   = in_color[" << vertNdx << "];\n";
            if (caseDef.dynamicIndexing)
            {
                if (caseDef.numClipDistances > 0)
                    src << "    for (int i = 0; i < " << caseDef.numClipDistances << "; ++i)\n"
                        << "        gl_ClipDistance[i] = gl_in[" << vertNdx << "].gl_ClipDistance[i];\n";
                if (caseDef.numCullDistances > 0)
                {
                    src << "    for (int i = 0; i < " << caseDef.numCullDistances << "; ++i)\n";
                    src << "    {\n";
                    if (!caseDef.readInFragmentShader)
                    {
                        src << "    gl_CullDistance[i] = (gl_in[" << vertNdx
                            << "].gl_Position.x >= 0.75f) ? -0.5f : 0.5f;\n";
                    }
                    else
                    {
                        src << "        gl_CullDistance[i] = (gl_in[" << vertNdx << "].gl_CullDistance[i] == ";
                        if (caseDef.enableTessellation)
                            src << "0.3f";
                        else
                            src << "0.1f";
                        src << ") ? ((gl_in[" << vertNdx << "].gl_Position.y < 0) ? -0.5f : 0.5f) : 0.4f;\n";
                    }
                    src << "    }\n";
                }
            }
            else
            {
                for (int i = 0; i < caseDef.numClipDistances; ++i)
                    src << "    gl_ClipDistance[" << i << "] = gl_in[" << vertNdx << "].gl_ClipDistance[" << i
                        << "];\n";

                for (int i = 0; i < caseDef.numCullDistances; ++i)
                {
                    if (!caseDef.readInFragmentShader)
                    {
                        src << "    gl_CullDistance[" << i << "] = (gl_in[" << vertNdx
                            << "].gl_Position.x >= 0.75f) ? -0.5f : 0.5f;\n";
                    }
                    else
                    {
                        src << "        gl_CullDistance[" << i << "] = (gl_in[" << vertNdx << "].gl_CullDistance[" << i
                            << "] == ";
                        if (caseDef.enableTessellation)
                            src << "0.3f";
                        else
                            src << "0.1f";
                        src << ") ? ((gl_in[" << vertNdx << "].gl_Position.y < 0) ? -0.5f : 0.5f) : 0.4f;\n";
                    }
                }
            }
            src << "    EmitVertex();\n";
        }
        src << "}\n";

        programCollection.glslSources.add("geom") << glu::GeometrySource(src.str());
    }

    // Fragment shader
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) in flat vec4 in_color;\n"
            << "layout(location = 0) out vec4 o_color;\n";
        if (caseDef.readInFragmentShader)
        {
            if (caseDef.numClipDistances > 0)
                src << "in float gl_ClipDistance[" << caseDef.numClipDistances << "];\n";
            if (caseDef.numCullDistances > 0)
                src << "in float gl_CullDistance[" << caseDef.numCullDistances << "];\n";
        }
        src << "\n"
            << "void main (void)\n"
            << "{\n";

        if (caseDef.readInFragmentShader)
        {
            src << "    o_color = vec4(in_color.r, "
                << (caseDef.numClipDistances > 0 ?
                        std::string("gl_ClipDistance[") + de::toString(caseDef.numClipDistances / 2) + "], " :
                        "0.0, ")
                << (caseDef.numCullDistances > 0 ?
                        std::string("gl_CullDistance[") + de::toString(caseDef.numCullDistances / 2) + "], " :
                        "0.0, ")
                << " 1.0);\n";
        }
        else
        {
            src << "    o_color = vec4(in_color.rgb + vec3(0.0, 0.0, 0.5), 1.0);\n"; // mix with a constant color in case variable wasn't passed correctly through stages
        }

        src << "}\n";

        programCollection.glslSources.add("frag") << glu::FragmentSource(src.str());
    }
}

void checkSupport(Context &context, const CaseDefinition caseDef)
{
    const InstanceInterface &vki      = context.getInstanceInterface();
    const VkPhysicalDevice physDevice = context.getPhysicalDevice();

    FeatureFlags requirements = (FeatureFlags)0;

    if (caseDef.numClipDistances > 0)
        requirements |= FEATURE_SHADER_CLIP_DISTANCE;
    if (caseDef.numCullDistances > 0)
        requirements |= FEATURE_SHADER_CULL_DISTANCE;
    if (caseDef.enableTessellation)
        requirements |= FEATURE_TESSELLATION_SHADER;
    if (caseDef.enableGeometry)
        requirements |= FEATURE_GEOMETRY_SHADER;

    requireFeatures(vki, physDevice, requirements);
}

tcu::TestStatus testClipDistance(Context &context, const CaseDefinition caseDef)
{
    // Check limits for supported features
    {
        const InstanceInterface &vki        = context.getInstanceInterface();
        const VkPhysicalDevice physDevice   = context.getPhysicalDevice();
        const VkPhysicalDeviceLimits limits = getPhysicalDeviceProperties(vki, physDevice).limits;

        if (caseDef.numClipDistances > 0 && limits.maxClipDistances < MAX_CLIP_DISTANCES)
            return tcu::TestStatus::fail("maxClipDistances smaller than the minimum required by the spec");
        if (caseDef.numCullDistances > 0 && limits.maxCullDistances < MAX_CULL_DISTANCES)
            return tcu::TestStatus::fail("maxCullDistances smaller than the minimum required by the spec");
        if (caseDef.numCullDistances > 0 &&
            limits.maxCombinedClipAndCullDistances < MAX_COMBINED_CLIP_AND_CULL_DISTANCES)
            return tcu::TestStatus::fail(
                "maxCombinedClipAndCullDistances smaller than the minimum required by the spec");
    }

    auto &bc     = context.getBinaryCollection();
    auto shaders = getShaderVector(bc);
    if (caseDef.enableTessellation)
    {
        shaders.emplace_back(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, bc.get("tesc"));
        shaders.emplace_back(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, bc.get("tese"));
    }
    if (caseDef.enableGeometry)
        shaders.emplace_back(VK_SHADER_STAGE_GEOMETRY_BIT, bc.get("geom"));

    const int numBars = MAX_COMBINED_CLIP_AND_CULL_DISTANCES;

    std::vector<Vec4> vertices;
    {
        const float dx = 2.0f / numBars;
        for (int i = 0; i < numBars; ++i)
        {
            const float x = -1.0f + dx * static_cast<float>(i);

            vertices.emplace_back(x, -1.0f, 0.0f, 1.0f);
            vertices.emplace_back(x, 1.0f, 0.0f, 1.0f);
            vertices.emplace_back(x + dx, -1.0f, 0.0f, 1.0f);

            vertices.emplace_back(x, 1.0f, 0.0f, 1.0f);
            vertices.emplace_back(x + dx, 1.0f, 0.0f, 1.0f);
            vertices.emplace_back(x + dx, -1.0f, 0.0f, 1.0f);
        }
    }

    tcu::TestLog &log = context.getTestContext().getLog();

    log << tcu::TestLog::Message << "Drawing " << numBars << " colored bars, clipping the first "
        << caseDef.numClipDistances << tcu::TestLog::EndMessage << tcu::TestLog::Message << "Using "
        << caseDef.numClipDistances << " ClipDistance(s) and " << caseDef.numCullDistances << " CullDistance(s)"
        << tcu::TestLog::EndMessage << tcu::TestLog::Message << "Expecting upper half of the clipped bars to be black."
        << tcu::TestLog::EndMessage;

    FrameBufferState framebufferState(RENDER_SIZE, RENDER_SIZE);
    PipelineState pipelineState(context.getDeviceProperties().limits.subPixelPrecisionBits);
    if (caseDef.enableTessellation)
        pipelineState.numPatchControlPoints = NUM_PATCH_CONTROL_POINTS;
    DrawCallData drawCallData(caseDef.topology, vertices);
    VulkanProgram vulkanProgram(shaders);

    VulkanDrawContext drawContext(context, framebufferState);
    drawContext.registerDrawObject(pipelineState, vulkanProgram, drawCallData);
    drawContext.draw();

    // Count black pixels in the whole image.
    const int numBlackPixels = countPixels(drawContext.getColorPixels(), Vec4(0.0f, 0.0f, 0.0f, 1.0f), Vec4());
    const IVec2 clipRegion   = IVec2(caseDef.numClipDistances * RENDER_SIZE / numBars, RENDER_SIZE / 2);
    // Cull is set to > 0.75 in the shader if caseDef.readInFragmentShader is false
    const int barsCulled = (int)deFloor((0.25f) / (1.0f / numBars));
    const IVec2 cullRegion =
        (caseDef.readInFragmentShader || caseDef.numCullDistances == 0) ? IVec2(0, 0) : IVec2(barsCulled, RENDER_SIZE);
    const int expectedClippedPixels = clipRegion.x() * clipRegion.y() + cullRegion.x() * cullRegion.y();
    // Make sure the bottom half has no black pixels (possible if image became corrupted).
    const int guardPixels   = countPixels(drawContext.getColorPixels(), IVec2(0, RENDER_SIZE / 2), clipRegion,
                                          Vec4(0.0f, 0.0f, 0.0f, 1.0f), Vec4());
    const bool fragColorsOk = caseDef.readInFragmentShader ?
                                  checkFragColors(drawContext.getColorPixels(), clipRegion,
                                                  caseDef.numClipDistances / 2, caseDef.numCullDistances > 0) :
                                  true;

    return (numBlackPixels == expectedClippedPixels && guardPixels == 0 && fragColorsOk ?
                tcu::TestStatus::pass("OK") :
                tcu::TestStatus::fail("Rendered image(s) are incorrect"));
}

} // namespace ClipDistance

namespace ClipDistanceComplementarity
{

void initPrograms(SourceCollections &programCollection, const int numClipDistances)
{
    // Vertex shader
    {
        DE_ASSERT(numClipDistances > 0);
        const int clipDistanceLastNdx = numClipDistances - 1;

        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) in vec4 v_position;    // we are passing ClipDistance in w component\n"
            << "\n"
            << "out gl_PerVertex {\n"
            << "    vec4  gl_Position;\n"
            << "    float gl_ClipDistance[" << numClipDistances << "];\n"
            << "};\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    gl_Position        = vec4(v_position.xyz, 1.0);\n";
        for (int i = 0; i < clipDistanceLastNdx; ++i)
            src << "    gl_ClipDistance[" << i << "] = 0.0;\n";
        src << "    gl_ClipDistance[" << clipDistanceLastNdx << "] = v_position.w;\n"
            << "}\n";

        programCollection.glslSources.add("vert") << glu::VertexSource(src.str());
    }

    // Fragment shader
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) out vec4 o_color;\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    o_color = vec4(1.0, 1.0, 1.0, 0.5);\n"
            << "}\n";

        programCollection.glslSources.add("frag") << glu::FragmentSource(src.str());
    }
}

void checkSupport(Context &context, const int)
{
    const InstanceInterface &vki      = context.getInstanceInterface();
    const VkPhysicalDevice physDevice = context.getPhysicalDevice();

    requireFeatures(vki, physDevice, FEATURE_SHADER_CLIP_DISTANCE);
}

tcu::TestStatus testComplementarity(Context &context, const int numClipDistances)
{
    const auto shaders = getShaderVector(context.getBinaryCollection());

    std::vector<Vec4> vertices;
    {
        de::Random rnd(1234);
        const int numSections = 16;
        const int numVerticesPerSection =
            4; // logical verticies, due to triangle list topology we actually use 6 per section

        DE_ASSERT(RENDER_SIZE_LARGE % numSections == 0);

        std::vector<float> clipDistances(numVerticesPerSection * numSections);
        for (int i = 0; i < static_cast<int>(clipDistances.size()); ++i)
            clipDistances[i] = rnd.getFloat(-1.0f, 1.0f);

        // Two sets of identical primitives, but with a different ClipDistance sign.
        for (int setNdx = 0; setNdx < 2; ++setNdx)
        {
            const float sign = (setNdx == 0 ? 1.0f : -1.0f);
            const float dx   = 2.0f / static_cast<float>(numSections);

            for (int i = 0; i < numSections; ++i)
            {
                const int ndxBase = numVerticesPerSection * i;
                const float x     = -1.0f + dx * static_cast<float>(i);
                const Vec4 p0     = Vec4(x, -1.0f, 0.0f, sign * clipDistances[ndxBase + 0]);
                const Vec4 p1     = Vec4(x, 1.0f, 0.0f, sign * clipDistances[ndxBase + 1]);
                const Vec4 p2     = Vec4(x + dx, 1.0f, 0.0f, sign * clipDistances[ndxBase + 2]);
                const Vec4 p3     = Vec4(x + dx, -1.0f, 0.0f, sign * clipDistances[ndxBase + 3]);

                vertices.push_back(p0);
                vertices.push_back(p1);
                vertices.push_back(p2);

                vertices.push_back(p2);
                vertices.push_back(p3);
                vertices.push_back(p0);
            }
        }
    }

    tcu::TestLog &log = context.getTestContext().getLog();

    log << tcu::TestLog::Message << "Draw two sets of primitives with blending, differing only with ClipDistance sign."
        << tcu::TestLog::EndMessage << tcu::TestLog::Message << "Using " << numClipDistances
        << " clipping plane(s), one of them possibly having negative values." << tcu::TestLog::EndMessage
        << tcu::TestLog::Message << "Expecting a uniform gray area, no missing (black) nor overlapped (white) pixels."
        << tcu::TestLog::EndMessage;

    FrameBufferState framebufferState(RENDER_SIZE_LARGE, RENDER_SIZE_LARGE);
    PipelineState pipelineState(context.getDeviceProperties().limits.subPixelPrecisionBits);
    pipelineState.blendEnable = true;
    DrawCallData drawCallData(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, vertices);
    VulkanProgram vulkanProgram(shaders);

    VulkanDrawContext drawContext(context, framebufferState);
    drawContext.registerDrawObject(pipelineState, vulkanProgram, drawCallData);
    drawContext.draw();

    const int numGrayPixels =
        countPixels(drawContext.getColorPixels(), Vec4(0.5f, 0.5f, 0.5f, 1.0f), Vec4(0.02f, 0.02f, 0.02f, 0.0f));
    const int numExpectedPixels = RENDER_SIZE_LARGE * RENDER_SIZE_LARGE;

    return (numGrayPixels == numExpectedPixels ? tcu::TestStatus::pass("OK") :
                                                 tcu::TestStatus::fail("Rendered image(s) are incorrect"));
}

} // namespace ClipDistanceComplementarity

namespace PolygonMode
{

struct CaseDefinition
{
    VkPolygonMode mode;
    float apexDepth;
    bool clipDistance;
};

void checkSupport(Context &context, const CaseDefinition params)
{
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_FILL_MODE_NON_SOLID);
    if (params.clipDistance)
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SHADER_CLIP_DISTANCE);
}

void initPrograms(SourceCollections &programs, const CaseDefinition params)
{
    std::ostringstream vert;
    vert << "#version 450\n"
         << "layout(location = 0) in vec4 position;\n"
         << "void main (void)\n"
         << "{\n"
         << "    gl_Position = vec4(position.xyz, 1.0);\n"
         << "    gl_PointSize = 1.0;\n";
    if (params.clipDistance)
        vert << "    gl_ClipDistance[0] = position.w;\n";
    vert << "}\n";
    programs.glslSources.add("vert") << glu::VertexSource(vert.str());
    programs.glslSources.add("frag") << glu::FragmentSource("#version 450\n"
                                                            "layout(location = 0) out vec4 color;\n"
                                                            "void main (void) { color = vec4(1.0); }\n");
}

tcu::TestStatus testPolygonMode(Context &context, const CaseDefinition params)
{
    // The Vulkan Polygon Mode section applies polygon mode after clipping.
    // Cutting both sides halfway joins (20.5, 32.5) to (44.5, 32.5).
    // Use exact pixel centers for both original and generated vertices.
    const FrameBufferState framebuffer(64, 64);
    PipelineState pipeline(context.getDeviceProperties().limits.subPixelPrecisionBits);
    pipeline.polygonMode = params.mode;
    VulkanProgram program(getShaderVector(context.getBinaryCollection()));
    auto &log = context.getTestContext().getLog();

    for (const bool clip : {false, true})
    {
        const std::vector<Vec4> vertices{
            Vec4(8.5f / 32 - 1, 48.5f / 32 - 1, 0.5f, 1.0f),
            Vec4(56.5f / 32 - 1, 48.5f / 32 - 1, 0.5f, 1.0f),
            Vec4(32.5f / 32 - 1, 16.5f / 32 - 1, clip ? params.apexDepth : 0.5f, clip ? -1.0f : 1.0f),
        };

        VulkanDrawContext draw(context, framebuffer);
        draw.registerDrawObject(pipeline, program, DrawCallData(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, vertices));
        draw.draw();
        const auto image = draw.getColorPixels();
        log << tcu::TestLog::Image(clip ? "Clipped" : "Control", "Rendered polygon", image);

        if (params.mode == VK_POLYGON_MODE_POINT)
        {
            const auto point = [&](int x, int y) { return image.getPixel(x, y).x() > 0.5f; };
            if (!point(8, 48) || !point(56, 48) || point(32, 16) == clip)
                return tcu::TestStatus::fail("Unexpected coverage at original polygon vertices");
            if (clip && (!point(20, 32) || !point(44, 32)))
                return tcu::TestStatus::fail("Missing vertices created by clipping");
            if (countPixels(image, Vec4(1.0f), Vec4()) != (clip ? 4 : 3))
                return tcu::TestStatus::fail("Unexpected extra points");
        }
        else
        {
            // Stay well away from the sloping sides and allow one row of
            // deviation for non-strict line rasterization.
            for (int x = 28; x <= 36; ++x)
            {
                const auto covered = [&](int y)
                { return countPixels(image, IVec2(x, y - 1), IVec2(1, 3), Vec4(1.0f), Vec4()) != 0; };
                if (!covered(48) || covered(40))
                    return tcu::TestStatus::fail("Unexpected coverage on the base or inside the polygon");
                if (covered(32) != clip)
                    return tcu::TestStatus::fail(clip ? "Missing edge created by clipping" :
                                                        "Unexpected interior edge");
            }
        }
    }
    return tcu::TestStatus::pass("OK");
}

} // namespace PolygonMode

namespace CullDistance
{
void checkSupport(Context &context)
{
    const InstanceInterface &vki      = context.getInstanceInterface();
    const VkPhysicalDevice physDevice = context.getPhysicalDevice();

    requireFeatures(vki, physDevice, FEATURE_SHADER_CULL_DISTANCE);
}

void initPrograms(SourceCollections &programCollection)
{
    // setup triangle with three per-vertex cull distance values:
    // v0: gl_CullDistance = {  0.0,  0.0, -1.0 };
    // v1: gl_CullDistance = {  0.0, -1.0,  0.0 };
    // v2: gl_CullDistance = { -1.0,  0.0,  0.0 };
    // each vertex has a negative cull distance value but the triangle must not
    // be culled because none of the three half-spaces is negative for all vertices

    programCollection.glslSources.add("vert")
        << glu::VertexSource("#version 450\n"
                             "layout(location = 0) in vec4 v_position;\n"
                             "out gl_PerVertex {\n"
                             "  vec4  gl_Position;\n"
                             "  float gl_CullDistance[3];\n"
                             "};\n"
                             "void main (void)\n"
                             "{\n"
                             "  gl_Position = v_position;\n"
                             "  gl_CullDistance[0] = 0.0 - float(gl_VertexIndex == 2);\n"
                             "  gl_CullDistance[1] = 0.0 - float(gl_VertexIndex == 1);\n"
                             "  gl_CullDistance[2] = 0.0 - float(gl_VertexIndex == 0);\n"
                             "}\n");

    programCollection.glslSources.add("frag") << glu::FragmentSource("#version 450\n"
                                                                     "layout(location = 0) out vec4 o_color;\n"
                                                                     "void main (void)\n"
                                                                     "{\n"
                                                                     "  o_color = vec4(1.0, 0.0, 0.0, 1.0);\n"
                                                                     "}\n");
}

tcu::TestStatus testCullDistance(Context &context)
{
    const auto shaders = getShaderVector(context.getBinaryCollection());

    std::vector<Vec4> vertices{
        {-3.0f, 0.0f, 0.0f, 1.0f},
        {0.0f, 3.0f, 0.0f, 1.0f},
        {0.0f, -3.0f, 0.0f, 1.0f},
    };

    VulkanProgram vulkanProgram(shaders);
    FrameBufferState framebufferState(RENDER_SIZE, RENDER_SIZE);
    PipelineState pipelineState(context.getDeviceProperties().limits.subPixelPrecisionBits);
    DrawCallData drawCallData(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, vertices);
    VulkanDrawContext drawContext(context, framebufferState);

    drawContext.registerDrawObject(pipelineState, vulkanProgram, drawCallData);
    drawContext.draw();

    const int numDrawnPixels =
        countPixels(drawContext.getColorPixels(), Vec4(1.0f, 0.0f, 0.0f, 1.0f), Vec4(0.02f, 0.02f, 0.02f, 0.0f));
    const int numExpectedPixels = RENDER_SIZE * RENDER_SIZE / 2;

    // triangle should be drawn and half of framebuffer should be filled with red color
    if (numDrawnPixels == numExpectedPixels)
        return tcu::TestStatus::pass("OK");

    return tcu::TestStatus::fail("Triangle was not drawn");
}

} // namespace CullDistance

namespace GuardBand
{

/*
 * TEST MECHANISM:
 *
 * Rasterizers usually convert window coordinates to a fixed-point format with a limited integer range, often 16
 * signed bits (about +-2^15 pixels) relative to some anchor point, and rely on guard band clipping: primitives that
 * stick out of the viewport but stay inside a larger "guard band" are not clipped, as long as the rasterizer can
 * represent their coordinates. If the guard band is even slightly too large, or clipping is imprecise, vertices that
 * cannot be represented reach the rasterizer and the primitive is rendered incorrectly. On some hardware this only
 * happens for a line whose out-of-range coordinate is on the line's minor axis (Mesa issue 16755).
 *
 * Each case draws one primitive into a 512x512 framebuffer. One of its vertices (the far vertex) is placed very far
 * away from the framebuffer, and the others (the near vertices) inside it. Each case has:
 *
 *     - A tested axis (X or Y): the one where the far vertex coordinate is placed close to the boundary under test,
 *       on the positive or negative side.
 *     - A cross axis: the other one. The far vertex coordinate along it is derived from the tested one to control the
 *       direction of the line, always going in the positive direction. The viewport is 4096 pixels long along this
 *       axis (see below).
 *
 *     c    = (256, 256)                                         // framebuffer center
 *     far  = tested axis: reference +- (boundary + offset)      // reference: viewport center or window origin
 *            cross axis:  c + |far.tested - c.tested| +- 256    // cross displacement 256 px larger (minor_overflow:
 *                                                               // the tested axis is the line's minor axis) or
 *                                                               // smaller (major_overflow) than the tested one
 *
 *     boundary: power of two where a typical fixed-point range ends (2^14, 2^15, 2^16), or very far (2^20).
 *     offset:   sub-pixel distance around the boundary (-0.5, -0.25, 0, +0.25, +0.5 px), to place the far vertex
 *               just inside, on or just beyond it, where an off-by-one guard band makes a difference.
 *
 *     dir  = (far - c) / abs(major-axis component of (far - c)) // unit step along the line's major axis
 *     near = c - 128 * dir                                      // inside the viewport, never clipped
 *
 * The near vertices are rounded to multiples of 1/16 px, so no implementation needs to snap them, and the line's near
 * end is nudged along the minor axis to cross the first checked row through a pixel center, away from rasterization
 * ties.
 *
 *     line:   near -> far
 *     wedge:  triangle with its base at near +- 10 px perpendicular to the line, and its apex at far; a thin wedge
 *             along the line, with long steep edges ending at the far vertex
 *
 * The viewport is long (4096) along the cross axis, so the cross coordinate stays representable for implementations
 * anchoring their range at the viewport center, which isolates an overflow on the tested axis. Implementations that
 * anchor elsewhere (e.g. the window origin) see both coordinates far out, near a corner of their range, which is
 * still valid coverage.
 *
 * Clip-space positions are scaled so that gl_Position.w is 4 for the far vertex and 0.5 for the near ones. This
 * exercises clipping with w != 1, as in perspective projections, while keeping window coordinates exact, since the
 * scale factors are powers of two.
 *
 * Checks, computed from the exact float positions used in the draw:
 *     line:  every major-axis row the segment crosses (after the near endpoint row) has a lit pixel within 1.5 px of
 *            the segment, except rows within 1/64 px of a rasterization tie; no pixel farther than 1.5 px is lit.
 *     wedge: pixels inside every edge by more than 1 px are lit, pixels outside any edge by more than 1 px are not.
 *
 * Variants:
 *     - Primitive: default, Bresenham and rectangular lines; wedge triangles.
 *     - Viewport on the tested axis: [0, 512) or [-1536, 512) (negative origin and center, partly outside the
 *       framebuffer).
 *     - Minor or major axis overflow (the latter as a control), axis and side.
 *     - Reference point, boundary (2^14, 2^15, 2^16 with sub-pixel offsets, and 2^20).
 */

enum class Primitive
{
    LineDefault = 0,
    LineBresenham,
    LineRectangular,
    Wedge,
};

enum class ViewportType
{
    Normal = 0,
    NegativeCenter,
};

enum class Reference
{
    Center = 0,
    Origin,
};

struct Params
{
    Primitive primitive;
    ViewportType viewportType;
    uint32_t axis;      // Tested axis: 0 for X, 1 for Y.
    bool positive;      // Side of the far vertex along the tested axis.
    bool minorOverflow; // True: the tested axis is the line's minor axis.
    Reference reference;
    uint32_t boundaryLog2;
    int32_t quarterOffset; // Additional distance from the boundary, in quarter pixels.

    bool isLine() const
    {
        return (primitive != Primitive::Wedge);
    }
};

using ParamsPtr = std::shared_ptr<const Params>;

constexpr int32_t kFramebufferSize = 512;
constexpr VkFormat kColorFormat    = VK_FORMAT_R8G8B8A8_UNORM;
constexpr double kCrossViewportSz  = 4096.0;     // Viewport size along the cross axis, in pixels.
constexpr double kSkew             = 256.0;      // Major minus minor displacement of the far vertex, in pixels.
constexpr double kNearDistance     = 128.0;      // Major-axis distance from the framebuffer center to the near end.
constexpr double kWedgeHalfWidth   = 10.0;       // Half width of the wedge base, in pixels.
constexpr double kSubPixelGrid     = 16.0;       // Grid for the near vertices (sub-pixel precision bits >= 4).
constexpr double kTieEpsilon       = 1.0 / 64.0; // Rows closer to a rasterization tie are not required to be lit.
constexpr double kMaxLineDistance  = 1.5;        // Max distance from lit pixel centers to the ideal segment.
constexpr double kWedgeMargin      = 1.0;        // Wedge pixels closer to an edge are not checked.
constexpr double kMaxExemptRatio   = 0.1;        // Max ratio of exempt rows before treating it as a test bug.
constexpr float kFarW              = 4.0f;       // gl_Position.w for the far vertex.
constexpr float kNearW             = 0.5f;       // gl_Position.w for the near vertices.

double snapToGrid(double v)
{
    return std::round(v * kSubPixelGrid) / kSubPixelGrid;
}

// Everything the draw and the checks need, computed on the host from the parameters.
struct Geometry
{
    tcu::DVec2 vpOrigin;
    tcu::DVec2 vpSize;
    std::vector<tcu::Vec4> clipPositions; // Vertices as pushed to the shader.
    std::vector<tcu::DVec2> window;       // The same vertices in window coordinates, from the float values.

    // Lines only.
    uint32_t majorAxis = 0u;
    std::vector<int> checkedRows; // Major-axis pixel indices that need a lit pixel.
    uint32_t exemptRows = 0u;     // Rows near a tie, not included in checkedRows.

    tcu::DVec2 vpCenter() const
    {
        return vpOrigin + vpSize / 2.0;
    }

    tcu::DVec2 toNdc(const tcu::DVec2 &w) const
    {
        return (w - vpCenter()) / (vpSize / 2.0);
    }

    tcu::DVec2 toWindow(const tcu::Vec4 &clip) const
    {
        const tcu::DVec2 ndc(static_cast<double>(clip.x()) / static_cast<double>(clip.w()),
                             static_cast<double>(clip.y()) / static_cast<double>(clip.w()));
        return ndc * (vpSize / 2.0) + vpCenter();
    }

    tcu::Vec4 toClip(const tcu::DVec2 &w, float clipW) const
    {
        const auto ndc = toNdc(w);
        return tcu::Vec4(static_cast<float>(ndc.x()) * clipW, static_cast<float>(ndc.y()) * clipW, 0.0f, clipW);
    }
};

// Minor-axis coordinate of the line through a and b at the given major-axis coordinate.
double minorAt(const tcu::DVec2 &a, const tcu::DVec2 &b, uint32_t majorAxis, double major)
{
    const auto minorAxis = 1u - majorAxis;
    return a[minorAxis] + (major - a[majorAxis]) * (b[minorAxis] - a[minorAxis]) / (b[majorAxis] - a[majorAxis]);
}

// Distance from a line position to the nearest rasterization tie, in pixels. The argument is the window coordinate of
// the line along its minor axis (the axis it advances less along, X for a mostly vertical line), taken where the line
// crosses the center of a row (a line of pixels across the major axis). Pixel centers are at half-integer
// coordinates, so an integer minor coordinate means the line passes exactly halfway between two pixel centers of the
// row (through the shared corner of their Bresenham diamonds, or on the edge of a non-strict line parallelogram), and
// which pixel gets the fragment depends on implementation-specific tie rules.
double tieDistance(double minor)
{
    const double frac = minor - std::floor(minor);
    return std::min(frac, 1.0 - frac);
}

Geometry computeGeometry(const Params &params)
{
    Geometry geom;

    const auto axis   = params.axis;
    const auto other  = 1u - axis;
    const double fbSz = static_cast<double>(kFramebufferSize);

    geom.vpOrigin[axis]  = ((params.viewportType == ViewportType::Normal) ? 0.0 : -1536.0);
    geom.vpSize[axis]    = ((params.viewportType == ViewportType::Normal) ? fbSz : 2048.0);
    geom.vpOrigin[other] = 0.0;
    geom.vpSize[other]   = kCrossViewportSz;

    const tcu::DVec2 center(fbSz / 2.0, fbSz / 2.0);
    const double refPoint = ((params.reference == Reference::Center) ? geom.vpCenter()[axis] : 0.0);
    const double sign     = (params.positive ? 1.0 : -1.0);
    const double distance = std::ldexp(1.0, static_cast<int>(params.boundaryLog2)) + params.quarterOffset / 4.0;

    tcu::DVec2 far;
    far[axis]  = refPoint + sign * distance;
    far[other] = center[other] + std::abs(far[axis] - center[axis]) + (params.minorOverflow ? kSkew : -kSkew);

    const auto majorAxis = (params.minorOverflow ? other : axis);
    const auto minorAxis = 1u - majorAxis;
    const auto dir       = (far - center) / std::abs(far[majorAxis] - center[majorAxis]);
    const auto majorDir  = ((far[majorAxis] > center[majorAxis]) ? 1 : -1);

    tcu::DVec2 nearP(snapToGrid(center.x() - kNearDistance * dir.x()),
                     snapToGrid(center.y() - kNearDistance * dir.y()));

    // First row after the one containing the near endpoint.
    const int nearRow  = static_cast<int>(std::floor(nearP[majorAxis]));
    const int firstRow = nearRow + majorDir;

    if (params.isLine())
    {
        // Move the near endpoint along the minor axis, on the sub-pixel grid, so that the line crosses the first
        // checked row center as far from a tie as possible. This matters for nearly diagonal lines, where the tie
        // phase barely changes from row to row.
        const double firstRowCenter = static_cast<double>(firstRow) + 0.5;
        const double baseMinor      = nearP[minorAxis];
        double bestScore            = std::numeric_limits<double>::max();
        for (int k = -8; k <= 8; ++k)
        {
            tcu::DVec2 candidate = nearP;
            candidate[minorAxis] = baseMinor + k / kSubPixelGrid;
            const double minor   = minorAt(candidate, far, majorAxis, firstRowCenter);
            const double score   = std::abs((minor - std::floor(minor)) - 0.5);
            if (score < bestScore)
            {
                bestScore = score;
                nearP     = candidate;
            }
        }
    }

    // The near vertices must be inside the framebuffer and the viewport, so they are never clipped.
    std::vector<tcu::DVec2> nearVertices;
    if (params.isLine())
        nearVertices.push_back(nearP);
    else
    {
        const auto lineDir = (far - nearP) / tcu::length(far - nearP);
        const tcu::DVec2 perp(-lineDir.y(), lineDir.x());
        for (const double s : {1.0, -1.0})
        {
            const auto v = nearP + perp * (s * kWedgeHalfWidth);
            nearVertices.emplace_back(snapToGrid(v.x()), snapToGrid(v.y()));
        }
    }

    for (const auto &v : nearVertices)
        for (uint32_t i = 0u; i < 2u; ++i)
        {
            if (v[i] < 0.0 || v[i] >= fbSz || v[i] < geom.vpOrigin[i] || v[i] >= geom.vpOrigin[i] + geom.vpSize[i])
                TCU_THROW(InternalError, "Near vertex outside the framebuffer or viewport");
        }

    for (const auto &v : nearVertices)
        geom.clipPositions.push_back(geom.toClip(v, kNearW));
    geom.clipPositions.push_back(geom.toClip(far, kFarW));

    for (const auto &clip : geom.clipPositions)
        geom.window.push_back(geom.toWindow(clip));

    if (params.isLine())
    {
        const auto &a     = geom.window.at(0u);
        const auto &b     = geom.window.at(1u);
        geom.majorAxis    = majorAxis;
        const int lastRow = ((majorDir > 0) ? kFramebufferSize - 2 : 1);

        for (int row = firstRow; (majorDir > 0) ? (row <= lastRow) : (row >= lastRow); row += majorDir)
        {
            const double minor = minorAt(a, b, majorAxis, static_cast<double>(row) + 0.5);

            // Stop when the line leaves the framebuffer through a side, with a one-pixel margin.
            if (minor < 1.0 || minor > fbSz - 1.0)
                break;

            if (tieDistance(minor) < kTieEpsilon)
                ++geom.exemptRows;
            else
                geom.checkedRows.push_back(row);
        }

        const auto total = geom.checkedRows.size() + geom.exemptRows;
        if (total == 0u || static_cast<double>(geom.exemptRows) > kMaxExemptRatio * static_cast<double>(total))
            TCU_THROW(InternalError, "Too many rows near a rasterization tie");
    }

    return geom;
}

void checkSupport(Context &context, ParamsPtr params)
{
    if (params->primitive == Primitive::LineBresenham || params->primitive == Primitive::LineRectangular)
    {
        if (!context.isDeviceFunctionalitySupported("VK_KHR_line_rasterization") &&
            !context.isDeviceFunctionalitySupported("VK_EXT_line_rasterization"))
            TCU_THROW(NotSupportedError, "VK_KHR_line_rasterization not supported");

        const auto &features = context.getLineRasterizationFeatures();
        if (params->primitive == Primitive::LineBresenham && !features.bresenhamLines)
            TCU_THROW(NotSupportedError, "bresenhamLines not supported");
        if (params->primitive == Primitive::LineRectangular && !features.rectangularLines)
            TCU_THROW(NotSupportedError, "rectangularLines not supported");
    }
}

void initPrograms(SourceCollections &dst, ParamsPtr)
{
    std::ostringstream vert;
    vert << "#version 460\n"
         << "layout (location=0) in vec4 inPos;\n"
         << "void main (void) {\n"
         << "    gl_Position = inPos;\n"
         << "}\n";
    dst.glslSources.add("vert") << glu::VertexSource(vert.str());

    std::ostringstream frag;
    frag << "#version 460\n"
         << "layout (location=0) out vec4 outColor;\n"
         << "void main (void) {\n"
         << "    outColor = vec4(1.0, 1.0, 1.0, 1.0);\n"
         << "}\n";
    dst.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

// Distance from p to the segment ab.
double segmentDistance(const tcu::DVec2 &p, const tcu::DVec2 &a, const tcu::DVec2 &b)
{
    const auto ab  = b - a;
    const double t = de::clamp(tcu::dot(p - a, ab) / tcu::dot(ab, ab), 0.0, 1.0);
    return tcu::length(p - (a + ab * t));
}

// Signed distance from p to the line through a and b, positive on the left side.
double edgeDistance(const tcu::DVec2 &p, const tcu::DVec2 &a, const tcu::DVec2 &b)
{
    const auto ab = b - a;
    return ((p.y() - a.y()) * ab.x() - (p.x() - a.x()) * ab.y()) / tcu::length(ab);
}

tcu::TestStatus testGuardBand(Context &context, ParamsPtr params)
{
    // Geometry first: a problem in it is a test bug, reported the same way on every implementation.
    const auto geom = computeGeometry(*params);

    const auto ctx = context.getContextCommonData();
    const tcu::IVec3 fbExtent(kFramebufferSize, kFramebufferSize, 1);
    const auto vkExtent   = makeExtent3D(fbExtent);
    const auto tcuFormat  = mapVkFormat(kColorFormat);
    const auto colorUsage = (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    const tcu::Vec4 clearColor(0.0f, 0.0f, 0.0f, 1.0f);
    const tcu::Vec4 geomColor(1.0f, 1.0f, 1.0f, 1.0f);
    auto &log = context.getTestContext().getLog();

    {
        std::ostringstream msg;
        msg << std::setprecision(17) << "Viewport origin " << geom.vpOrigin << " size " << geom.vpSize
            << "; vertices (window):";
        for (const auto &w : geom.window)
            msg << " " << w;
        if (params->isLine())
            msg << "; checked rows: " << geom.checkedRows.size() << ", rows near a tie: " << geom.exemptRows;
        log << tcu::TestLog::Message << msg.str() << tcu::TestLog::EndMessage;
    }

    ImageWithBuffer colorBuffer(ctx.vkd, ctx.device, ctx.allocator, vkExtent, kColorFormat, colorUsage,
                                VK_IMAGE_TYPE_2D);

    // Vertex buffer with the clip-space positions.
    const auto &positions       = geom.clipPositions;
    const auto vertexBufferSize = static_cast<VkDeviceSize>(de::dataSize(positions));
    const auto vertexBufferInfo = makeBufferCreateInfo(vertexBufferSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    BufferWithMemory vertexBuffer(ctx.vkd, ctx.device, ctx.allocator, vertexBufferInfo, HostIntent::W);
    vertexBuffer.writeData(de::dataOrNull(positions), de::dataSize(positions));
    const VkDeviceSize vertexBufferOffset = 0ull;

    const auto pipelineLayout = makePipelineLayout(ctx.vkd, ctx.device);
    const auto renderPass     = makeRenderPass(ctx.vkd, ctx.device, kColorFormat);
    const auto framebuffer =
        makeFramebuffer(ctx.vkd, ctx.device, *renderPass, colorBuffer.getImageView(), vkExtent.width, vkExtent.height);

    const auto &binaries  = context.getBinaryCollection();
    const auto vertShader = createShaderModule(ctx.vkd, ctx.device, binaries.get("vert"));
    const auto fragShader = createShaderModule(ctx.vkd, ctx.device, binaries.get("frag"));

    const std::vector<VkViewport> viewports(
        1u, makeViewport(static_cast<float>(geom.vpOrigin.x()), static_cast<float>(geom.vpOrigin.y()),
                         static_cast<float>(geom.vpSize.x()), static_cast<float>(geom.vpSize.y()), 0.0f, 1.0f));
    const std::vector<VkRect2D> scissors(1u, makeRect2D(fbExtent));

    VkPipelineRasterizationLineStateCreateInfoEXT lineState = initVulkanStructure();
    lineState.lineRasterizationMode =
        ((params->primitive == Primitive::LineBresenham) ? VK_LINE_RASTERIZATION_MODE_BRESENHAM_EXT :
                                                           VK_LINE_RASTERIZATION_MODE_RECTANGULAR_EXT);
    const bool useLineState =
        (params->primitive == Primitive::LineBresenham || params->primitive == Primitive::LineRectangular);

    VkPipelineRasterizationStateCreateInfo rasterizationState =
        initVulkanStructure(useLineState ? &lineState : nullptr);
    rasterizationState.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizationState.cullMode    = VK_CULL_MODE_NONE;
    rasterizationState.frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizationState.lineWidth   = 1.0f;

    const auto topology = (params->isLine() ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);

    const auto pipeline =
        makeGraphicsPipeline(ctx.vkd, ctx.device, *pipelineLayout, *vertShader, VK_NULL_HANDLE, VK_NULL_HANDLE,
                             VK_NULL_HANDLE, *fragShader, *renderPass, viewports, scissors, topology, 0u, 0u,
                             nullptr /* default: vec4 at location 0, binding 0 */, &rasterizationState);

    CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    beginCommandBuffer(ctx.vkd, cmdBuffer);
    beginRenderPass(ctx.vkd, cmdBuffer, *renderPass, *framebuffer, scissors.at(0u), clearColor);
    ctx.vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);
    ctx.vkd.cmdBindVertexBuffers(cmdBuffer, 0u, 1u, &vertexBuffer.get(), &vertexBufferOffset);
    ctx.vkd.cmdDraw(cmdBuffer, de::sizeU32(positions), 1u, 0u, 0u);
    endRenderPass(ctx.vkd, cmdBuffer);
    copyImageToBuffer(ctx.vkd, cmdBuffer, colorBuffer.getImage(), colorBuffer.getBuffer(), fbExtent.swizzle(0, 1));
    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    invalidateAlloc(ctx.vkd, ctx.device, colorBuffer.getBufferAllocation());
    const tcu::ConstPixelBufferAccess result(tcuFormat, fbExtent, colorBuffer.getBufferAllocation().getHostPtr());

    // Verification mechanism: valid implementations may rasterize these primitives differently (line rules, tie
    // breaking, clipping precision), so there is no single exact reference image. Instead of generating an approximate
    // one, the reference is built on the fly from the result itself:
    //
    //   1. The reference starts as a copy of the result.
    //   2. Pixels the rules decide get their expected value: pixels too far from the primitive must be black, pixels
    //      well inside a wedge must be white, and for lines every checked row must have a lit pixel close to the
    //      ideal line (if none is found, the pixel under the ideal line is set to white).
    //   3. Pixels the rules do not decide (near edges, near ties) keep the result value.
    //
    // When the result is acceptable, the reference matches it entirely and a memcmp is enough. Otherwise,
    // floatThresholdCompare logs the result, the reference and an error mask showing exactly where pixels were
    // expected to be lit or unlit.
    tcu::TextureLevel referenceLevel(tcuFormat, fbExtent.x(), fbExtent.y());
    const auto reference = referenceLevel.getAccess();
    tcu::copy(reference, result);

    const auto isLit = [&result](int x, int y) { return (result.getPixel(x, y).x() > 0.5f); };

    if (params->isLine())
    {
        const auto &a        = geom.window.at(0u);
        const auto &b        = geom.window.at(1u);
        const auto majorAxis = geom.majorAxis;

        for (int y = 0; y < fbExtent.y(); ++y)
            for (int x = 0; x < fbExtent.x(); ++x)
            {
                const tcu::DVec2 pc(x + 0.5, y + 0.5);
                if (segmentDistance(pc, a, b) > kMaxLineDistance)
                    reference.setPixel(clearColor, x, y);
            }

        for (const int row : geom.checkedRows)
        {
            const double minor = minorAt(a, b, majorAxis, static_cast<double>(row) + 0.5);
            bool found         = false;
            for (int m = static_cast<int>(std::floor(minor - kMaxLineDistance));
                 m <= static_cast<int>(std::floor(minor + kMaxLineDistance)) && !found; ++m)
            {
                const int x = ((majorAxis == 0u) ? row : m);
                const int y = ((majorAxis == 0u) ? m : row);
                if (x < 0 || y < 0 || x >= fbExtent.x() || y >= fbExtent.y())
                    continue;
                found = (isLit(x, y) && segmentDistance(tcu::DVec2(x + 0.5, y + 0.5), a, b) <= kMaxLineDistance);
            }

            if (!found)
            {
                // Mark the pixel containing the ideal line as expected.
                const int m = static_cast<int>(std::floor(minor));
                const int x = ((majorAxis == 0u) ? row : m);
                const int y = ((majorAxis == 0u) ? m : row);
                reference.setPixel(geomColor, x, y);
            }
        }
    }
    else
    {
        const auto &v       = geom.window;
        const double orient = ((edgeDistance(v.at(2u), v.at(0u), v.at(1u)) > 0.0) ? 1.0 : -1.0);

        for (int y = 0; y < fbExtent.y(); ++y)
            for (int x = 0; x < fbExtent.x(); ++x)
            {
                const tcu::DVec2 pc(x + 0.5, y + 0.5);
                double minDist = std::numeric_limits<double>::max();
                for (size_t e = 0u; e < v.size(); ++e)
                    minDist = std::min(minDist, orient * edgeDistance(pc, v.at(e), v.at((e + 1u) % v.size())));

                if (minDist > kWedgeMargin)
                    reference.setPixel(geomColor, x, y);
                else if (minDist < -kWedgeMargin)
                    reference.setPixel(clearColor, x, y);
            }
    }

    const auto dataSize = static_cast<size_t>(tcu::getPixelSize(tcuFormat) * fbExtent.x() * fbExtent.y());
    if (!log.logAllImages() && std::memcmp(reference.getDataPtr(), result.getDataPtr(), dataSize) == 0)
        return tcu::TestStatus::pass("Pass");

    if (!tcu::floatThresholdCompare(log, "Result", "", reference, result, tcu::Vec4(0.0f), tcu::COMPARE_LOG_ON_ERROR))
        TCU_FAIL("Unexpected primitive coverage; check log for details --");

    return tcu::TestStatus::pass("Pass");
}

// Far vertex distances for each case: (boundary log2, quarter-pixel offset).
std::vector<std::pair<uint32_t, int32_t>> getDistances(Primitive primitive, bool minorOverflow)
{
    std::vector<std::pair<uint32_t, int32_t>> distances;

    if (!minorOverflow)
        distances = {{15u, -1}, {15u, 0}, {15u, 1}};
    else if (primitive == Primitive::Wedge)
        distances = {{15u, -2}, {15u, -1}, {15u, 0}, {15u, 1}, {15u, 2}};
    else
    {
        for (const uint32_t boundaryLog2 : {14u, 15u, 16u})
            for (int32_t quarterOffset = -2; quarterOffset <= 2; ++quarterOffset)
                distances.emplace_back(boundaryLog2, quarterOffset);
        distances.emplace_back(20u, 0);
    }

    return distances;
}

std::string getCaseName(Reference reference, uint32_t boundaryLog2, int32_t quarterOffset)
{
    const auto absOffset = std::abs(quarterOffset);
    DE_ASSERT(absOffset <= 2);
    const std::string offsetName =
        ((quarterOffset == 0) ? std::string("0") :
                                std::string(quarterOffset < 0 ? "m" : "p") + ((absOffset == 1) ? "0_25" : "0_5"));

    return std::string(reference == Reference::Center ? "from_center_" : "from_origin_") +
           std::to_string(1u << boundaryLog2) + "_" + offsetName;
}

// Cases for one primitive, viewport type and overflow type.
void addOverflowTests(tcu::TestCaseGroup *overflowGroup, Primitive primitive, ViewportType viewportType,
                      bool minorOverflow)
{
    for (const uint32_t axis : {0u, 1u})
        for (const bool positive : {true, false})
        {
            const auto sideName = std::string(positive ? "pos_" : "neg_") + (axis == 0u ? "x" : "y");

            addTestGroup2(overflowGroup, sideName,
                          [primitive, viewportType, minorOverflow, axis, positive](tcu::TestCaseGroup *sideGroup)
                          {
                              for (const auto reference : {Reference::Center, Reference::Origin})
                                  for (const auto &distance : getDistances(primitive, minorOverflow))
                                  {
                                      const auto params = std::make_shared<const Params>(
                                          Params{primitive, viewportType, axis, positive, minorOverflow, reference,
                                                 distance.first, distance.second});
                                      addFunctionCaseWithPrograms(
                                          sideGroup, getCaseName(reference, distance.first, distance.second),
                                          checkSupport, initPrograms, testGuardBand, params);
                                  }
                          });
        }
}

// Overflow groups for one primitive and viewport type.
void addViewportTests(tcu::TestCaseGroup *vpGroup, Primitive primitive, ViewportType viewportType)
{
    // Wedges only use the minor overflow geometry.
    for (const bool minorOverflow : {true, false})
    {
        if (minorOverflow || primitive != Primitive::Wedge)
        {
            addTestGroup2(vpGroup, (minorOverflow ? "minor_overflow" : "major_overflow"),
                          [primitive, viewportType, minorOverflow](tcu::TestCaseGroup *group)
                          { addOverflowTests(group, primitive, viewportType, minorOverflow); });
        }
    }
}

// Viewport groups for one primitive.
void addPrimitiveTests(tcu::TestCaseGroup *primGroup, Primitive primitive)
{
    const std::vector<std::pair<ViewportType, const char *>> viewportTypes{
        {ViewportType::Normal, "normal"},
        {ViewportType::NegativeCenter, "negative_center"},
    };

    for (const auto &viewportCase : viewportTypes)
    {
        const auto viewportType = viewportCase.first;
        addTestGroup2(primGroup, viewportCase.second,
                      [primitive, viewportType](tcu::TestCaseGroup *group)
                      { addViewportTests(group, primitive, viewportType); });
    }
}

void addGuardBandTests(tcu::TestCaseGroup *guardBandGroup)
{
    const std::vector<std::pair<Primitive, const char *>> primitives{
        {Primitive::LineDefault, "line_default"},
        {Primitive::LineBresenham, "line_bresenham"},
        {Primitive::LineRectangular, "line_rectangular"},
        {Primitive::Wedge, "wedge_triangle"},
    };

    for (const auto &primitiveCase : primitives)
    {
        const auto primitive = primitiveCase.first;
        addTestGroup2(guardBandGroup, primitiveCase.second,
                      [primitive](tcu::TestCaseGroup *group) { addPrimitiveTests(group, primitive); });
    }
}

} // namespace GuardBand

void addClippingTests(tcu::TestCaseGroup *clippingTestsGroup)
{
    tcu::TestContext &testCtx = clippingTestsGroup->getTestContext();

    // Clipping against the clip volume
    {
        using namespace ClipVolume;

        static const VkPrimitiveTopology cases[] = {
            VK_PRIMITIVE_TOPOLOGY_POINT_LIST,
            VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
            VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY,
            VK_PRIMITIVE_TOPOLOGY_LINE_STRIP,
            VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY,
            VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
            VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY,
            VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
            VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY,
            VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN,
        };

        MovePtr<tcu::TestCaseGroup> clipVolumeGroup(new tcu::TestCaseGroup(testCtx, "clip_volume"));

        // Fully inside the clip volume
        {
            MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "inside"));

            for (int caseNdx = 0; caseNdx < DE_LENGTH_OF_ARRAY(cases); ++caseNdx)
                addFunctionCaseWithPrograms<VkPrimitiveTopology>(
                    group.get(), getPrimitiveTopologyShortName(cases[caseNdx]), primitivesInsideOutsideCheckSupport,
                    initPrograms, testPrimitivesInside, cases[caseNdx]);

            clipVolumeGroup->addChild(group.release());
        }

        // Fully outside the clip volume
        {
            MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "outside"));

            for (int caseNdx = 0; caseNdx < DE_LENGTH_OF_ARRAY(cases); ++caseNdx)
                addFunctionCaseWithPrograms<VkPrimitiveTopology>(
                    group.get(), getPrimitiveTopologyShortName(cases[caseNdx]), primitivesInsideOutsideCheckSupport,
                    initPrograms, testPrimitivesOutside, cases[caseNdx]);

            clipVolumeGroup->addChild(group.release());
        }

        // Depth clamping
        {
            MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "depth_clamp"));

            for (int caseNdx = 0; caseNdx < DE_LENGTH_OF_ARRAY(cases); ++caseNdx)
                addFunctionCaseWithPrograms<VkPrimitiveTopology>(
                    group.get(), getPrimitiveTopologyShortName(cases[caseNdx]), primitivesDepthClampCheckSupport,
                    initPrograms, testPrimitivesDepthClamp, cases[caseNdx]);

            clipVolumeGroup->addChild(group.release());
        }

        // Depth clipping
        {
            MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "depth_clip"));

            for (int caseNdx = 0; caseNdx < DE_LENGTH_OF_ARRAY(cases); ++caseNdx)
                addFunctionCaseWithPrograms<VkPrimitiveTopology>(
                    group.get(), getPrimitiveTopologyShortName(cases[caseNdx]), primitivesDepthClipCheckSupport,
                    initPrograms, testPrimitivesDepthClip, cases[caseNdx]);

            clipVolumeGroup->addChild(group.release());
        }

        // Large points and wide lines
        {
            // \note For both points and lines, if an unsupported size/width is selected, the nearest supported size will be chosen.
            //       We do have to check for feature support though.

            MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "clipped"));

            addFunctionCaseWithPrograms(group.get(), "large_points", largePointsCheckSupport, initProgramsPointSize,
                                        testLargePoints);

            addFunctionCaseWithPrograms<LineOrientation>(group.get(), "wide_lines_axis_aligned", wideLinesCheckSupport,
                                                         initPrograms, testWideLines, LINE_ORIENTATION_AXIS_ALIGNED);
            addFunctionCaseWithPrograms<LineOrientation>(group.get(), "wide_lines_diagonal", wideLinesCheckSupport,
                                                         initPrograms, testWideLines, LINE_ORIENTATION_DIAGONAL);

            clipVolumeGroup->addChild(group.release());
        }

        clippingTestsGroup->addChild(clipVolumeGroup.release());
    }

    {
        using namespace PolygonMode;
        MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "polygon_mode"));
        for (const auto mode : {VK_POLYGON_MODE_LINE, VK_POLYGON_MODE_POINT})
        {
            const std::string prefix = mode == VK_POLYGON_MODE_LINE ? "line_" : "point_";
            addFunctionCaseWithPrograms<CaseDefinition>(group.get(), prefix + "near", checkSupport, initPrograms,
                                                        testPolygonMode, {mode, -0.5f, false});
            addFunctionCaseWithPrograms<CaseDefinition>(group.get(), prefix + "far", checkSupport, initPrograms,
                                                        testPolygonMode, {mode, 1.5f, false});
            addFunctionCaseWithPrograms<CaseDefinition>(group.get(), prefix + "clip_distance", checkSupport,
                                                        initPrograms, testPolygonMode, {mode, 0.5f, true});
        }
        clippingTestsGroup->addChild(group.release());
    }

    // User-defined clip planes
    {
        MovePtr<tcu::TestCaseGroup> clipDistanceGroup(new tcu::TestCaseGroup(testCtx, "user_defined"));

        // ClipDistance, CullDistance and maxCombinedClipAndCullDistances usage
        {
            using namespace ClipDistance;

            static const struct
            {
                const char *const groupName;
                bool useCullDistance;
            } caseGroups[] = {
                {"clip_distance", false},
                {"clip_cull_distance", true},
            };

            static const struct
            {
                const char *const name;
                bool readInFragmentShader;
            } fragmentShaderReads[] = {

                {"", false}, {"_fragmentshader_read", true}};

            const uint32_t flagTessellation = 1u << 0;
            const uint32_t flagGeometry     = 1u << 1;

            for (int groupNdx = 0; groupNdx < DE_LENGTH_OF_ARRAY(caseGroups); ++groupNdx)
                for (int indexingMode = 0; indexingMode < 2; ++indexingMode)
                {
                    const bool dynamicIndexing = (indexingMode == 1);
                    const std::string mainGroupName =
                        de::toString(caseGroups[groupNdx].groupName) + (dynamicIndexing ? "_dynamic_index" : "");

                    MovePtr<tcu::TestCaseGroup> mainGroup(new tcu::TestCaseGroup(testCtx, mainGroupName.c_str()));

                    for (uint32_t shaderMask = 0u; shaderMask <= (flagTessellation | flagGeometry); ++shaderMask)
                    {
                        const bool useTessellation = (shaderMask & flagTessellation) != 0;
                        const bool useGeometry     = (shaderMask & flagGeometry) != 0;
                        const std::string shaderGroupName =
                            std::string("vert") + (useTessellation ? "_tess" : "") + (useGeometry ? "_geom" : "");

                        MovePtr<tcu::TestCaseGroup> shaderGroup(
                            new tcu::TestCaseGroup(testCtx, shaderGroupName.c_str()));

                        for (int numClipPlanes = 1; numClipPlanes <= MAX_CLIP_DISTANCES; ++numClipPlanes)
                            for (int fragmentShaderReadNdx = 0;
                                 fragmentShaderReadNdx < DE_LENGTH_OF_ARRAY(fragmentShaderReads);
                                 ++fragmentShaderReadNdx)
                            {
                                const int numCullPlanes =
                                    (caseGroups[groupNdx].useCullDistance ?
                                         std::min(static_cast<int>(MAX_CULL_DISTANCES),
                                                  MAX_COMBINED_CLIP_AND_CULL_DISTANCES - numClipPlanes) :
                                         0);
                                const std::string caseName =
                                    de::toString(numClipPlanes) +
                                    (numCullPlanes > 0 ? "_" + de::toString(numCullPlanes) : "") +
                                    de::toString(fragmentShaderReads[fragmentShaderReadNdx].name);
                                const VkPrimitiveTopology topology =
                                    (useTessellation ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST :
                                                       VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);

                                addFunctionCaseWithPrograms<CaseDefinition>(
                                    shaderGroup.get(), caseName, checkSupport, initPrograms, testClipDistance,
                                    CaseDefinition(topology, numClipPlanes, numCullPlanes, useTessellation, useGeometry,
                                                   dynamicIndexing,
                                                   fragmentShaderReads[fragmentShaderReadNdx].readInFragmentShader));
                            }
                        mainGroup->addChild(shaderGroup.release());
                    }
                    clipDistanceGroup->addChild(mainGroup.release());
                }
        }
        clippingTestsGroup->addChild(clipDistanceGroup.release());

        // Complementarity criterion (i.e. clipped and not clipped areas must add up to a complete primitive with no holes nor overlap)
        {
            using namespace ClipDistanceComplementarity;

            MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "complementarity"));

            for (int numClipDistances = 1; numClipDistances <= MAX_CLIP_DISTANCES; ++numClipDistances)
                addFunctionCaseWithPrograms<int>(group.get(), de::toString(numClipDistances).c_str(), checkSupport,
                                                 initPrograms, testComplementarity, numClipDistances);

            clippingTestsGroup->addChild(group.release());
        }

        {
            using namespace CullDistance;

            MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "misc"));

            addFunctionCaseWithPrograms(group.get(), "negative_and_non_negative_cull_distance", checkSupport,
                                        initPrograms, testCullDistance);

            clippingTestsGroup->addChild(group.release());
        }
    }

    // Guard band clipping with vertices far outside the viewport
    addTestGroup2(clippingTestsGroup, "guard_band", GuardBand::addGuardBandTests);
}

} // namespace

tcu::TestCaseGroup *createTests(tcu::TestContext &testCtx, const std::string &name)
{
    return createTestGroup(testCtx, name.c_str(), addClippingTests);
}

} // namespace vkt::clipping
