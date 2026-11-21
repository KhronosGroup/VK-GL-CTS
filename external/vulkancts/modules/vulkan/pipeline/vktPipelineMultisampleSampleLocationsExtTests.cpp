/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2017 Advanced Micro Devices, Inc.
 * Copyright (c) 2017 The Khronos Group Inc.
 * Copyright (c) 2023 LunarG, Inc.
 * Copyright (c) 2023 Nintendo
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
 * \brief Tests for VK_EXT_sample_locations and std sample locations
 *//*--------------------------------------------------------------------*/

#include "vktPipelineMultisampleSampleLocationsExtTests.hpp"
#include "vktPipelineSampleLocationsUtil.hpp"
#include "vktPipelineMakeUtil.hpp"
#include "vktTestCase.hpp"
#include "vktTestGroupUtil.hpp"
#include "vktTestCaseUtil.hpp"

#include "vkMemUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkTypeUtil.hpp"
#include "vkRefUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkPrograms.hpp"
#include "vkImageUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkBarrierUtil.hpp"

#include "deUniquePtr.hpp"
#include "deRandom.hpp"
#include "deMath.h"

#include "tcuTestLog.hpp"
#include "tcuImageCompare.hpp"
#include "tcuTextureUtil.hpp"
#include "tcuRGBA.hpp"
#include "tcuVectorUtil.hpp"

#include <string>
#include <vector>
#include <set>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace vkt
{
namespace pipeline
{
namespace
{
using namespace vk;
using de::MovePtr;
using tcu::RGBA;
using tcu::UVec2;
using tcu::UVec4;
using tcu::Vec2;
using tcu::Vec4;

static const uint32_t STENCIL_REFERENCE = 1u;
static const float DEPTH_CLEAR          = 1.0f;
static const float DEPTH_REFERENCE      = 0.5f;
static const Vec4 CLEAR_COLOR_0         = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
static const Vec4 CLEAR_COLOR_1         = Vec4(0.5f, 0.25f, 0.75f, 1.0f);
static const VkDeviceSize ZERO          = 0u;

template <typename T>
inline const T *dataOrNullPtr(const std::vector<T> &v)
{
    return (v.empty() ? nullptr : &v[0]);
}

template <typename T>
inline T *dataOrNullPtr(std::vector<T> &v)
{
    return (v.empty() ? nullptr : &v[0]);
}

template <typename T>
inline void append(std::vector<T> &first, const std::vector<T> &second)
{
    first.insert(first.end(), second.begin(), second.end());
}

//! Order a Vector by X, Y, Z, and W
template <typename VectorT>
struct LessThan
{
    bool operator()(const VectorT &v1, const VectorT &v2) const
    {
        for (int i = 0; i < VectorT::SIZE; ++i)
        {
            if (v1[i] == v2[i])
                continue;
            else
                return v1[i] < v2[i];
        }

        return false;
    }
};

//! Similar to the class in vktTestCaseUtil.hpp, but uses Arg0 directly rather than through a InstanceFunction1
template <typename Arg0>
class FunctionProgramsSimple1
{
public:
    typedef void (*Function)(vk::SourceCollections &dst, Arg0 arg0);
    FunctionProgramsSimple1(Function func) : m_func(func)
    {
    }
    void init(vk::SourceCollections &dst, const Arg0 &arg0) const
    {
        m_func(dst, arg0);
    }

private:
    const Function m_func;
};

//! Convenience function to create a TestCase based on a freestanding initPrograms and a TestInstance implementation
template <typename Instance, typename Arg0>
void addInstanceTestCaseWithPrograms(tcu::TestCaseGroup *group, const std::string &name,
                                     typename FunctionSupport1<Arg0>::Function checkSupport,
                                     typename FunctionProgramsSimple1<Arg0>::Function initPrograms, Arg0 arg0)
{
    group->addChild(
        new InstanceFactory1WithSupport<Instance, Arg0, FunctionSupport1<Arg0>, FunctionProgramsSimple1<Arg0>>(
            group->getTestContext(), name, FunctionProgramsSimple1<Arg0>(initPrograms), arg0,
            typename FunctionSupport1<Arg0>::Args(checkSupport, arg0)));
}

void checkSampleLocationsExt(Context &context)
{
    context.requireDeviceFunctionality("VK_EXT_sample_locations");
}

void checkSupportSampleLocations(Context &context, bool useStdLocations)
{
    if (useStdLocations)
    {
        const auto &limits = context.getDeviceProperties().limits;
        if (!limits.standardSampleLocations)
            TCU_THROW(NotSupportedError, "standardSampleLocations not supported");
    }
    else
        checkSampleLocationsExt(context);
}

std::string getString(const VkSampleCountFlagBits sampleCount)
{
    std::ostringstream str;
    str << "samples_" << static_cast<uint32_t>(sampleCount);
    return str.str();
}

bool isSupportedDepthStencilFormat(const InstanceInterface &vki, const VkPhysicalDevice physDevice,
                                   const VkFormat format)
{
    VkFormatProperties formatProps;
    vki.getPhysicalDeviceFormatProperties(physDevice, format, &formatProps);
    return (formatProps.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
}

VkFormat findSupportedDepthStencilFormat(Context &context, const bool useDepth, const bool useStencil)
{
    const InstanceInterface &vki      = context.getInstanceInterface();
    const VkPhysicalDevice physDevice = context.getPhysicalDevice();

    if (useDepth && !useStencil)
        return VK_FORMAT_D16_UNORM; // must be supported

    // One of these formats must be supported.

    if (isSupportedDepthStencilFormat(vki, physDevice, VK_FORMAT_D24_UNORM_S8_UINT))
        return VK_FORMAT_D24_UNORM_S8_UINT;

    if (isSupportedDepthStencilFormat(vki, physDevice, VK_FORMAT_D32_SFLOAT_S8_UINT))
        return VK_FORMAT_D32_SFLOAT_S8_UINT;

    return VK_FORMAT_UNDEFINED;
}

void checkFragmentShadingRateRequirements(Context &context, uint32_t sampleCount)
{
    const auto &vki           = context.getInstanceInterface();
    const auto physicalDevice = context.getPhysicalDevice();

    context.requireDeviceFunctionality("VK_KHR_fragment_shading_rate");

    if (!context.getFragmentShadingRateFeatures().pipelineFragmentShadingRate)
        TCU_THROW(NotSupportedError, "pipelineFragmentShadingRate not supported");

    // Fetch information about supported fragment shading rates
    uint32_t supportedFragmentShadingRateCount = 0;
    vki.getPhysicalDeviceFragmentShadingRatesKHR(physicalDevice, &supportedFragmentShadingRateCount, nullptr);

    std::vector<vk::VkPhysicalDeviceFragmentShadingRateKHR> supportedFragmentShadingRates(
        supportedFragmentShadingRateCount,
        {vk::VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_KHR, nullptr, vk::VK_SAMPLE_COUNT_1_BIT, {1, 1}});
    vki.getPhysicalDeviceFragmentShadingRatesKHR(physicalDevice, &supportedFragmentShadingRateCount,
                                                 supportedFragmentShadingRates.data());

    bool requiredRateFound = false;
    for (const auto &rate : supportedFragmentShadingRates)
    {
        if ((rate.fragmentSize.width == 2u) && (rate.fragmentSize.height == 2u) && (rate.sampleCounts & sampleCount))
        {
            requiredRateFound = true;
            break;
        }
    }

    if (!requiredRateFound)
        TCU_THROW(NotSupportedError, "Required FragmentShadingRate not supported");
}

VkImageAspectFlags getImageAspectFlags(const VkFormat format)
{
    const tcu::TextureFormat tcuFormat = mapVkFormat(format);

    if (tcuFormat.order == tcu::TextureFormat::DS)
        return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    else if (tcuFormat.order == tcu::TextureFormat::D)
        return VK_IMAGE_ASPECT_DEPTH_BIT;
    else if (tcuFormat.order == tcu::TextureFormat::S)
        return VK_IMAGE_ASPECT_STENCIL_BIT;

    DE_FATAL("Format not handled");
    return 0u;
}

VkPhysicalDeviceSampleLocationsPropertiesEXT getSampleLocationsPropertiesEXT(Context &context)
{
    const InstanceInterface &vki          = context.getInstanceInterface();
    const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();

    VkPhysicalDeviceSampleLocationsPropertiesEXT sampleLocationsProperties;
    std::memset(&sampleLocationsProperties, 0, sizeof(sampleLocationsProperties));

    sampleLocationsProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT;
    sampleLocationsProperties.pNext = nullptr;

    VkPhysicalDeviceProperties2 properties = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, // VkStructureType               sType;
        &sampleLocationsProperties,                     // void*                         pNext;
        VkPhysicalDeviceProperties(),                   // VkPhysicalDeviceProperties    properties;
    };

    vki.getPhysicalDeviceProperties2(physicalDevice, &properties);

    return sampleLocationsProperties;
}

inline uint32_t numSamplesPerPixel(const MultisamplePixelGrid &pixelGrid)
{
    return static_cast<uint32_t>(pixelGrid.samplesPerPixel());
}

inline VkSampleLocationsInfoEXT makeEmptySampleLocationsInfo()
{
    const VkSampleLocationsInfoEXT info = {
        VK_STRUCTURE_TYPE_SAMPLE_LOCATIONS_INFO_EXT, // VkStructureType               sType;
        nullptr,                                     // const void*                   pNext;
        (VkSampleCountFlagBits)0,                    // VkSampleCountFlagBits         sampleLocationsPerPixel;
        makeExtent2D(0, 0),                          // VkExtent2D                    sampleLocationGridSize;
        0,                                           // uint32_t                      sampleLocationsCount;
        nullptr,                                     // const VkSampleLocationEXT*    pSampleLocations;
    };
    return info;
}

void logPixelGrid(tcu::TestLog &log, const VkPhysicalDeviceSampleLocationsPropertiesEXT &sampleLocationsProperties,
                  const MultisamplePixelGrid &pixelGrid)
{
    log << tcu::TestLog::Section("pixelGrid", "Multisample pixel grid configuration:") << tcu::TestLog::Message
        << sampleLocationsProperties << tcu::TestLog::EndMessage << tcu::TestLog::Message
        << "Specified grid size = " << pixelGrid.size() << tcu::TestLog::EndMessage;

    for (uint32_t gridY = 0; gridY < pixelGrid.size().y(); ++gridY)
        for (uint32_t gridX = 0; gridX < pixelGrid.size().x(); ++gridX)
        {
            log << tcu::TestLog::Message << "Pixel(" << gridX << ", " << gridY << ")" << tcu::TestLog::EndMessage;

            for (uint32_t sampleNdx = 0; sampleNdx < numSamplesPerPixel(pixelGrid); ++sampleNdx)
            {
                const VkSampleLocationEXT &loc = pixelGrid.getSample(gridX, gridY, sampleNdx);
                log << tcu::TestLog::Message << "* Sample(" << sampleNdx << ") = " << Vec2(loc.x, loc.y)
                    << tcu::TestLog::EndMessage;
            }
        }

    log << tcu::TestLog::Message << "Sample locations visualization" << tcu::TestLog::EndMessage;

    {
        const uint32_t height = deMinu32(1u << sampleLocationsProperties.sampleLocationSubPixelBits,
                                         16u); // increase if you want more precision
        const uint32_t width  = 2 * height;    // works well with a fixed-size font
        std::vector<char> buffer(width * height);

        for (uint32_t gridY = 0; gridY < pixelGrid.size().y(); ++gridY)
            for (uint32_t gridX = 0; gridX < pixelGrid.size().x(); ++gridX)
            {
                std::fill(buffer.begin(), buffer.end(), '.');

                for (uint32_t sampleNdx = 0; sampleNdx < numSamplesPerPixel(pixelGrid); ++sampleNdx)
                {
                    const VkSampleLocationEXT &loc = pixelGrid.getSample(gridX, gridY, sampleNdx);
                    const uint32_t ndx =
                        deMinu32(width - 1, static_cast<uint32_t>(static_cast<float>(width) * loc.x)) +
                        deMinu32(height - 1, static_cast<uint32_t>(static_cast<float>(height) * loc.y)) * width;
                    const uint32_t evenNdx = ndx - ndx % 2;

                    buffer[evenNdx]     = '[';
                    buffer[evenNdx + 1] = ']';
                }

                std::ostringstream str;
                str << "Pixel(" << gridX << ", " << gridY << ")\n";

                for (uint32_t lineNdx = 0; lineNdx < height; ++lineNdx)
                {
                    str.write(&buffer[width * lineNdx], width);
                    str << "\n";
                }

                log << tcu::TestLog::Message << str.str() << tcu::TestLog::EndMessage;
            }
    }

    log << tcu::TestLog::EndSection;
}

//! Place samples very close to each other
void fillSampleLocationsPacked(MultisamplePixelGrid &grid, const uint32_t subPixelBits)
{
    const uint32_t numLocations = 1u << subPixelBits;
    const int offset[3]         = {-1, 0, 1};
    de::Random rng(214);

    for (uint32_t gridY = 0; gridY < grid.size().y(); ++gridY)
        for (uint32_t gridX = 0; gridX < grid.size().x(); ++gridX)
        {
            // Will start placing from this location
            const UVec2 baseLocationNdx(rng.getUint32() % numLocations, rng.getUint32() % numLocations);
            UVec2 locationNdx = baseLocationNdx;

            std::set<UVec2, LessThan<UVec2>> takenLocationIndices;
            for (uint32_t sampleNdx = 0; sampleNdx < numSamplesPerPixel(grid); /* no increment */)
            {
                if (takenLocationIndices.find(locationNdx) == takenLocationIndices.end())
                {
                    const VkSampleLocationEXT location = {
                        static_cast<float>(locationNdx.x()) / static_cast<float>(numLocations), // float x;
                        static_cast<float>(locationNdx.y()) / static_cast<float>(numLocations), // float y;
                    };

                    grid.setSample(gridX, gridY, sampleNdx, location);
                    takenLocationIndices.insert(locationNdx);

                    ++sampleNdx; // next sample
                }

                // Find next location by applying a small offset. Just keep iterating if a redundant location is chosen
                locationNdx.x() = static_cast<uint32_t>(deClamp32(
                    locationNdx.x() + offset[rng.getUint32() % DE_LENGTH_OF_ARRAY(offset)], 0u, numLocations - 1));
                locationNdx.y() = static_cast<uint32_t>(deClamp32(
                    locationNdx.y() + offset[rng.getUint32() % DE_LENGTH_OF_ARRAY(offset)], 0u, numLocations - 1));
            }
        }
}

//! Unorm/int compare, very low threshold as we are expecting near-exact values
bool compareGreenImage(tcu::TestLog &log, const char *name, const char *description,
                       const tcu::ConstPixelBufferAccess &image)
{
    tcu::TextureLevel greenImage(image.getFormat(), image.getWidth(), image.getHeight());
    tcu::clear(greenImage.getAccess(), tcu::RGBA::green().toIVec());
    return tcu::intThresholdCompare(log, name, description, greenImage.getAccess(), image, tcu::UVec4(2u),
                                    tcu::COMPARE_LOG_RESULT);
}

//! Silent compare - no logging
bool intThresholdCompare(const tcu::ConstPixelBufferAccess &reference, const tcu::ConstPixelBufferAccess &result,
                         const UVec4 &threshold)
{
    using namespace tcu;

    int width  = reference.getWidth();
    int height = reference.getHeight();
    int depth  = reference.getDepth();
    UVec4 maxDiff(0, 0, 0, 0);

    TCU_CHECK_INTERNAL(result.getWidth() == width && result.getHeight() == height && result.getDepth() == depth);

    for (int z = 0; z < depth; z++)
    {
        for (int y = 0; y < height; y++)
        {
            for (int x = 0; x < width; x++)
            {
                IVec4 refPix = reference.getPixelInt(x, y, z);
                IVec4 cmpPix = result.getPixelInt(x, y, z);
                UVec4 diff   = abs(refPix - cmpPix).cast<uint32_t>();

                maxDiff = max(maxDiff, diff);
            }
        }
    }

    return boolAll(lessThanEqual(maxDiff, threshold));
}

int countUniqueColors(const tcu::ConstPixelBufferAccess &image)
{
    const UVec4 colorThreshold(1u);
    std::vector<tcu::IVec4> colors;

    for (int y = 0; y < image.getHeight(); ++y)
        for (int x = 0; x < image.getWidth(); ++x)
        {
            const auto color = image.getPixelInt(x, y);

            bool found = false;
            for (const auto &existingColor : colors)
            {
                const UVec4 diff = abs(color - existingColor).cast<uint32_t>();

                if (boolAll(lessThanEqual(diff, colorThreshold)))
                {
                    found = true;
                    break;
                }
            }

            if (!found)
            {
                colors.push_back(color);
            }
        }

    return static_cast<int>(colors.size());
}

Move<VkImage> makeImage(const DeviceInterface &vk, const VkDevice device, const VkImageCreateFlags flags,
                        const VkFormat format, const UVec2 &size, const VkSampleCountFlagBits samples,
                        const VkImageUsageFlags usage)
{
    const VkImageCreateInfo imageParams = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                             // const void* pNext;
        flags,                               // VkImageCreateFlags flags;
        VK_IMAGE_TYPE_2D,                    // VkImageType imageType;
        format,                              // VkFormat format;
        makeExtent3D(size.x(), size.y(), 1), // VkExtent3D extent;
        1u,                                  // uint32_t mipLevels;
        1u,                                  // uint32_t arrayLayers;
        samples,                             // VkSampleCountFlagBits samples;
        VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling tiling;
        usage,                               // VkImageUsageFlags usage;
        VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode sharingMode;
        0u,                                  // uint32_t queueFamilyIndexCount;
        nullptr,                             // const uint32_t* pQueueFamilyIndices;
        VK_IMAGE_LAYOUT_UNDEFINED,           // VkImageLayout initialLayout;
    };
    return createImage(vk, device, &imageParams);
}

Move<VkEvent> makeEvent(const DeviceInterface &vk, const VkDevice device)
{
    const VkEventCreateInfo createInfo = {
        VK_STRUCTURE_TYPE_EVENT_CREATE_INFO, // VkStructureType       sType;
        nullptr,                             // const void*           pNext;
        (VkEventCreateFlags)0,               // VkEventCreateFlags    flags;
    };
    return createEvent(vk, device, &createInfo);
}

//! Generate NDC space sample locations at each framebuffer pixel
//! Data is filled starting at pixel (0,0) and for each pixel there are numSamples locations
std::vector<Vec2> genFramebufferSampleLocations(const MultisamplePixelGrid &pixelGrid, const UVec2 &gridSize,
                                                const UVec2 &framebufferSize)
{
    std::vector<Vec2> locations;

    for (uint32_t y = 0; y < framebufferSize.y(); ++y)
        for (uint32_t x = 0; x < framebufferSize.x(); ++x)
            for (uint32_t sampleNdx = 0; sampleNdx < numSamplesPerPixel(pixelGrid); ++sampleNdx)
            {
                const VkSampleLocationEXT &location =
                    pixelGrid.getSample(x % gridSize.x(), y % gridSize.y(), sampleNdx);
                const float globalX = location.x + static_cast<float>(x);
                const float globalY = location.y + static_cast<float>(y);

                // Transform to [-1, 1] space
                locations.push_back(Vec2(-1.0f + 2.0f * (globalX / static_cast<float>(framebufferSize.x())),
                                         -1.0f + 2.0f * (globalY / static_cast<float>(framebufferSize.y()))));
            }

    return locations;
}

struct PositionColor
{
    tcu::Vec4 position;
    tcu::Vec4 color;

    PositionColor(const tcu::Vec4 &pos, const tcu::Vec4 &col) : position(pos), color(col)
    {
    }
};

std::vector<PositionColor> genVerticesFullQuad(const Vec4 &color = Vec4(1.0f), const float z = 0.0f)
{
    const PositionColor vertices[] = {
        PositionColor(Vec4(1.0f, -1.0f, z, 1.0f), color), PositionColor(Vec4(-1.0f, -1.0f, z, 1.0f), color),
        PositionColor(Vec4(-1.0f, 1.0f, z, 1.0f), color),

        PositionColor(Vec4(-1.0f, 1.0f, z, 1.0f), color), PositionColor(Vec4(1.0f, 1.0f, z, 1.0f), color),
        PositionColor(Vec4(1.0f, -1.0f, z, 1.0f), color),
    };

    return std::vector<PositionColor>(vertices, vertices + DE_LENGTH_OF_ARRAY(vertices));
}

//! Some abstract geometry with angled edges, to make multisampling visible.
std::vector<PositionColor> genVerticesShapes(const Vec4 &color = Vec4(1.0f), const float z = 0.0f)
{
    std::vector<PositionColor> vertices;

    const float numSteps  = 16.0f;
    const float angleStep = (2.0f * DE_PI) / numSteps;

    for (float a = 0.0f; a <= 2.0f * DE_PI; a += angleStep)
    {
        vertices.push_back(PositionColor(Vec4(1.0f * deFloatCos(a), 1.0f * deFloatSin(a), z, 1.0f), color));
        vertices.push_back(
            PositionColor(Vec4(0.1f * deFloatCos(a - angleStep), 0.1f * deFloatSin(a - angleStep), z, 1.0f), color));
        vertices.push_back(
            PositionColor(Vec4(0.1f * deFloatCos(a + angleStep), 0.1f * deFloatSin(a + angleStep), z, 1.0f), color));
    }

    return vertices;
}

//! Stencil op that only allows drawing over the cleared area of an attachment.
inline VkStencilOpState stencilOpStateDrawOnce(void)
{
    return makeStencilOpState(VK_STENCIL_OP_KEEP,  // stencil fail
                              VK_STENCIL_OP_ZERO,  // depth & stencil pass
                              VK_STENCIL_OP_KEEP,  // depth only fail
                              VK_COMPARE_OP_EQUAL, // compare op
                              ~0u,                 // compare mask
                              ~0u,                 // write mask
                              STENCIL_REFERENCE);  // reference
}

//! Stencil op that simply increments the buffer with each passing test.
inline VkStencilOpState stencilOpStateIncrement(void)
{
    return makeStencilOpState(VK_STENCIL_OP_KEEP,                // stencil fail
                              VK_STENCIL_OP_INCREMENT_AND_CLAMP, // depth & stencil pass
                              VK_STENCIL_OP_KEEP,                // depth only fail
                              VK_COMPARE_OP_ALWAYS,              // compare op
                              ~0u,                               // compare mask
                              ~0u,                               // write mask
                              STENCIL_REFERENCE);                // reference
}

//! A few preconfigured vertex attribute configurations
enum VertexInputConfig
{
    VERTEX_INPUT_NONE = 0u,
    VERTEX_INPUT_VEC4,
    VERTEX_INPUT_VEC4_VEC4,
};

//! Create a MSAA pipeline, with max per-sample shading
void preparePipelineWrapper(GraphicsPipelineWrapper &gpw, const std::vector<VkDynamicState> &dynamicState,
                            const PipelineLayoutWrapper &pipelineLayout, const VkRenderPass renderPass,
                            const ShaderWrapper vertexModule, const ShaderWrapper fragmentModule,
                            const uint32_t subpassIndex, const VkViewport &viewport, const VkRect2D scissor,
                            const VkSampleCountFlagBits numSamples, const bool useSampleLocations,
                            const VkSampleLocationsInfoEXT &sampleLocationsInfo, const bool useDepth,
                            const bool useStencil, const VertexInputConfig vertexInputConfig,
                            const VkPrimitiveTopology topology, const VkStencilOpState &stencilOpState,
                            const bool useFragmentShadingRate, const bool useStdLocations)
{
    std::vector<VkVertexInputBindingDescription> vertexInputBindingDescriptions;
    std::vector<VkVertexInputAttributeDescription> vertexInputAttributeDescriptions;

    const uint32_t sizeofVec4 = static_cast<uint32_t>(sizeof(Vec4));

    switch (vertexInputConfig)
    {
    case VERTEX_INPUT_NONE:
        break;

    case VERTEX_INPUT_VEC4:
        vertexInputBindingDescriptions.push_back(
            makeVertexInputBindingDescription(0u, sizeofVec4, VK_VERTEX_INPUT_RATE_VERTEX));
        vertexInputAttributeDescriptions.push_back(
            makeVertexInputAttributeDescription(0u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, 0u));
        break;

    case VERTEX_INPUT_VEC4_VEC4:
        vertexInputBindingDescriptions.push_back(
            makeVertexInputBindingDescription(0u, 2u * sizeofVec4, VK_VERTEX_INPUT_RATE_VERTEX));
        vertexInputAttributeDescriptions.push_back(
            makeVertexInputAttributeDescription(0u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, 0u));
        vertexInputAttributeDescriptions.push_back(
            makeVertexInputAttributeDescription(1u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, sizeofVec4));
        break;

    default:
        DE_FATAL("Vertex input config not supported");
        break;
    }

    const VkPipelineVertexInputStateCreateInfo vertexInputStateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,    // VkStructureType sType;
        nullptr,                                                      // const void* pNext;
        (VkPipelineVertexInputStateCreateFlags)0,                     // VkPipelineVertexInputStateCreateFlags flags;
        static_cast<uint32_t>(vertexInputBindingDescriptions.size()), // uint32_t vertexBindingDescriptionCount;
        dataOrNullPtr(
            vertexInputBindingDescriptions), // const VkVertexInputBindingDescription* pVertexBindingDescriptions;
        static_cast<uint32_t>(vertexInputAttributeDescriptions.size()), // uint32_t vertexAttributeDescriptionCount;
        dataOrNullPtr(
            vertexInputAttributeDescriptions), // const VkVertexInputAttributeDescription* pVertexAttributeDescriptions;
    };

    const VkPipelineSampleLocationsStateCreateInfoEXT pipelineSampleLocationsCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_SAMPLE_LOCATIONS_STATE_CREATE_INFO_EXT, // VkStructureType             sType;
        nullptr,                                                           // const void*                 pNext;
        useSampleLocations,  // VkBool32                    sampleLocationsEnable;
        sampleLocationsInfo, // VkSampleLocationsInfoEXT    sampleLocationsInfo;
    };

    const auto pNext = (useStdLocations ? nullptr : &pipelineSampleLocationsCreateInfo);

    const VkPipelineMultisampleStateCreateInfo pipelineMultisampleStateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, // VkStructureType sType;
        pNext,                                                    // const void* pNext;
        (VkPipelineMultisampleStateCreateFlags)0,                 // VkPipelineMultisampleStateCreateFlags flags;
        numSamples,                                               // VkSampleCountFlagBits rasterizationSamples;
        VK_TRUE,                                                  // VkBool32 sampleShadingEnable;
        1.0f,                                                     // float minSampleShading;
        nullptr,                                                  // const VkSampleMask* pSampleMask;
        VK_FALSE,                                                 // VkBool32 alphaToCoverageEnable;
        VK_FALSE                                                  // VkBool32 alphaToOneEnable;
    };

    VkPipelineDepthStencilStateCreateInfo pipelineDepthStencilStateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                    // const void* pNext;
        (VkPipelineDepthStencilStateCreateFlags)0,                  // VkPipelineDepthStencilStateCreateFlags flags;
        useDepth,                                                   // VkBool32 depthTestEnable;
        true,                                                       // VkBool32 depthWriteEnable;
        VK_COMPARE_OP_LESS,                                         // VkCompareOp depthCompareOp;
        VK_FALSE,                                                   // VkBool32 depthBoundsTestEnable;
        useStencil,                                                 // VkBool32 stencilTestEnable;
        stencilOpState,                                             // VkStencilOpState front;
        stencilOpState,                                             // VkStencilOpState back;
        0.0f,                                                       // float minDepthBounds;
        1.0f,                                                       // float maxDepthBounds;
    };

    const VkPipelineDynamicStateCreateInfo dynamicStateCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                              // const void* pNext;
        (VkPipelineDynamicStateCreateFlags)0,                 // VkPipelineDynamicStateCreateFlags flags;
        static_cast<uint32_t>(dynamicState.size()),           // uint32_t dynamicStateCount;
        dataOrNullPtr(dynamicState),                          // const VkDynamicState* pDynamicStates;
    };

    const VkPipelineColorBlendAttachmentState colorBlendAttachmentState{
        VK_FALSE,                // VkBool32                 blendEnable
        VK_BLEND_FACTOR_ZERO,    // VkBlendFactor            srcColorBlendFactor
        VK_BLEND_FACTOR_ZERO,    // VkBlendFactor            dstColorBlendFactor
        VK_BLEND_OP_ADD,         // VkBlendOp                colorBlendOp
        VK_BLEND_FACTOR_ZERO,    // VkBlendFactor            srcAlphaBlendFactor
        VK_BLEND_FACTOR_ZERO,    // VkBlendFactor            dstAlphaBlendFactor
        VK_BLEND_OP_ADD,         // VkBlendOp                alphaBlendOp
        VK_COLOR_COMPONENT_R_BIT // VkColorComponentFlags    colorWriteMask
            | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT};

    VkPipelineColorBlendStateCreateInfo colorBlendStateCreateInfoDefault = initVulkanStructure();
    colorBlendStateCreateInfoDefault.attachmentCount                     = 1u;
    colorBlendStateCreateInfoDefault.pAttachments                        = &colorBlendAttachmentState;

    const std::vector<VkViewport> viewports{viewport};
    const std::vector<VkRect2D> scissors{scissor};

    VkPipelineFragmentShadingRateStateCreateInfoKHR shadingRateStateCreateInfo{
        VK_STRUCTURE_TYPE_PIPELINE_FRAGMENT_SHADING_RATE_STATE_CREATE_INFO_KHR, // VkStructureType sType;
        nullptr,                                                                // const void* pNext;
        {2, 2},                                                                 // VkExtent2D fragmentSize;
        {VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR,
         VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR}, // VkFragmentShadingRateCombinerOpKHR combinerOps[2];
    };

    gpw.setDefaultTopology(topology)
        .setDynamicState(&dynamicStateCreateInfo)
        .setDefaultRasterizationState()
        .setupVertexInputState(&vertexInputStateInfo)
        .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, renderPass, subpassIndex, vertexModule,
                                          nullptr, ShaderWrapper(), ShaderWrapper(), ShaderWrapper(), nullptr,
                                          (useFragmentShadingRate ? &shadingRateStateCreateInfo : nullptr))
        .setupFragmentShaderState(pipelineLayout, renderPass, subpassIndex, fragmentModule,
                                  &pipelineDepthStencilStateInfo, &pipelineMultisampleStateInfo)
        .setupFragmentOutputState(renderPass, subpassIndex, &colorBlendStateCreateInfoDefault,
                                  &pipelineMultisampleStateInfo)
        .setMonolithicPipelineLayout(pipelineLayout)
        .buildPipeline();
}

void preparePipelineWrapperSinglePassColor(
    GraphicsPipelineWrapper &gpw, const std::vector<VkDynamicState> &dynamicState,
    const PipelineLayoutWrapper &pipelineLayout, const VkRenderPass renderPass, const ShaderWrapper vertexModule,
    const ShaderWrapper fragmentModule, const VkViewport &viewport, const VkRect2D scissor,
    const VkSampleCountFlagBits numSamples, const bool useSampleLocations,
    const VkSampleLocationsInfoEXT &sampleLocationsInfo, const VertexInputConfig vertexInputConfig,
    const VkPrimitiveTopology topology, const bool useFragmentShadingRate, const bool useStdLocations)
{
    preparePipelineWrapper(gpw, dynamicState, pipelineLayout, renderPass, vertexModule, fragmentModule,
                           /*subpass*/ 0u, viewport, scissor, numSamples, useSampleLocations, sampleLocationsInfo,
                           /*depth test*/ false, /*stencil test*/ false, vertexInputConfig, topology,
                           stencilOpStateIncrement(), useFragmentShadingRate, useStdLocations);
}

//! Utility to build and maintain render pass, framebuffer and related resources.
//! Use bake() before using the render pass.
class RenderTarget
{
public:
    RenderTarget(void)
    {
        nextSubpass();
    }

    //! Returns an attachment index that is used to reference this attachment later
    uint32_t addAttachment(const VkImage image, const VkImageView imageView, const VkAttachmentDescriptionFlags flags,
                           const VkFormat format, const VkSampleCountFlagBits numSamples,
                           const VkAttachmentLoadOp loadOp, const VkAttachmentStoreOp storeOp,
                           const VkAttachmentLoadOp stencilLoadOp, const VkAttachmentStoreOp stencilStoreOp,
                           const VkImageLayout initialLayout, const VkImageLayout finalLayout,
                           const VkClearValue clearValue,
                           const VkSampleLocationsInfoEXT *pInitialSampleLocations = nullptr)
    {
        const uint32_t index = static_cast<uint32_t>(m_attachments.size());

        m_images.push_back(image);
        m_attachments.push_back(imageView);
        m_attachmentDescriptions.push_back(
            makeAttachmentDescription(flags,          // VkAttachmentDescriptionFlags flags;
                                      format,         // VkFormat format;
                                      numSamples,     // VkSampleCountFlagBits samples;
                                      loadOp,         // VkAttachmentLoadOp loadOp;
                                      storeOp,        // VkAttachmentStoreOp storeOp;
                                      stencilLoadOp,  // VkAttachmentLoadOp stencilLoadOp;
                                      stencilStoreOp, // VkAttachmentStoreOp stencilStoreOp;
                                      initialLayout,  // VkImageLayout initialLayout;
                                      finalLayout     // VkImageLayout finalLayout;
                                      ));
        m_clearValues.push_back(clearValue); // always add, even if unused

        if (pInitialSampleLocations)
        {
            const VkAttachmentSampleLocationsEXT attachmentSampleLocations = {
                index,                    // uint32_t                    attachmentIndex;
                *pInitialSampleLocations, // VkSampleLocationsInfoEXT    sampleLocationsInfo;
            };
            m_attachmentSampleLocations.push_back(attachmentSampleLocations);
        }

        return index;
    }

    void addSubpassColorAttachment(const uint32_t attachmentIndex, const VkImageLayout subpassLayout,
                                   const VkSampleLocationsInfoEXT *pSampleLocations = nullptr)
    {
        m_subpasses.back().colorAttachmentReferences.push_back(makeAttachmentReference(attachmentIndex, subpassLayout));
        m_subpasses.back().resolveAttachmentReferences.push_back(
            makeAttachmentReference(VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED));

        if (pSampleLocations)
        {
            const VkSubpassSampleLocationsEXT subpassSampleLocations = {
                static_cast<uint32_t>(m_subpasses.size() - 1), // uint32_t                    subpassIndex;
                *pSampleLocations,                             // VkSampleLocationsInfoEXT    sampleLocationsInfo;
            };
            m_subpassSampleLocations.push_back(subpassSampleLocations);
        }
    }

    void addSubpassColorAttachmentWithResolve(const uint32_t colorAttachmentIndex,
                                              const VkImageLayout colorSubpassLayout,
                                              const uint32_t resolveAttachmentIndex,
                                              const VkImageLayout resolveSubpassLayout,
                                              const VkSampleLocationsInfoEXT *pSampleLocations = nullptr)
    {
        m_subpasses.back().colorAttachmentReferences.push_back(
            makeAttachmentReference(colorAttachmentIndex, colorSubpassLayout));
        m_subpasses.back().resolveAttachmentReferences.push_back(
            makeAttachmentReference(resolveAttachmentIndex, resolveSubpassLayout));

        if (pSampleLocations)
        {
            const VkSubpassSampleLocationsEXT subpassSampleLocations = {
                static_cast<uint32_t>(m_subpasses.size() - 1), // uint32_t                    subpassIndex;
                *pSampleLocations,                             // VkSampleLocationsInfoEXT    sampleLocationsInfo;
            };
            m_subpassSampleLocations.push_back(subpassSampleLocations);
        }
    }

    void addSubpassDepthStencilAttachment(const uint32_t attachmentIndex, const VkImageLayout subpassLayout,
                                          const VkSampleLocationsInfoEXT *pSampleLocations = nullptr)
    {
        m_subpasses.back().depthStencilAttachmentReferences.push_back(
            makeAttachmentReference(attachmentIndex, subpassLayout));

        if (pSampleLocations)
        {
            const VkSubpassSampleLocationsEXT subpassSampleLocations = {
                static_cast<uint32_t>(m_subpasses.size() - 1), // uint32_t                    subpassIndex;
                *pSampleLocations,                             // VkSampleLocationsInfoEXT    sampleLocationsInfo;
            };
            m_subpassSampleLocations.push_back(subpassSampleLocations);
        }
    }

    void addSubpassInputAttachment(const uint32_t attachmentIndex, const VkImageLayout subpassLayout)
    {
        m_subpasses.back().inputAttachmentReferences.push_back(makeAttachmentReference(attachmentIndex, subpassLayout));
    }

    void addSubpassPreserveAttachment(const uint32_t attachmentIndex)
    {
        m_subpasses.back().preserveAttachmentReferences.push_back(attachmentIndex);
    }

    void nextSubpass(void)
    {
        m_subpasses.push_back(SubpassDescription());
    }

    //! Create a RenderPass and Framebuffer based on provided attachments
    void bake(const DeviceInterface &vk, const VkDevice device, const PipelineConstructionType pipelineConstructionType,
              const UVec2 &framebufferSize)
    {
        const uint32_t numSubpasses = static_cast<uint32_t>(m_subpasses.size());

        std::vector<VkSubpassDescription> subpassDescriptions;
        std::vector<VkSubpassDependency> subpassDependencies;
        for (uint32_t subpassNdx = 0; subpassNdx < numSubpasses; ++subpassNdx)
        {
            const SubpassDescription &sd           = m_subpasses[subpassNdx];
            const VkSubpassDescription description = {
                (VkSubpassDescriptionFlags)0,                               // VkSubpassDescriptionFlags flags;
                VK_PIPELINE_BIND_POINT_GRAPHICS,                            // VkPipelineBindPoint pipelineBindPoint;
                static_cast<uint32_t>(sd.inputAttachmentReferences.size()), // uint32_t inputAttachmentCount;
                dataOrNullPtr(sd.inputAttachmentReferences), // const VkAttachmentReference* pInputAttachments;
                static_cast<uint32_t>(sd.colorAttachmentReferences.size()), // uint32_t colorAttachmentCount;
                dataOrNullPtr(sd.colorAttachmentReferences),   // const VkAttachmentReference* pColorAttachments;
                dataOrNullPtr(sd.resolveAttachmentReferences), // const VkAttachmentReference* pResolveAttachments;
                dataOrNullPtr(
                    sd.depthStencilAttachmentReferences), // const VkAttachmentReference* pDepthStencilAttachment;
                static_cast<uint32_t>(sd.preserveAttachmentReferences.size()), // uint32_t preserveAttachmentCount;
                dataOrNullPtr(sd.preserveAttachmentReferences)                 // const uint32_t* pPreserveAttachments;
            };
            subpassDescriptions.push_back(description);

            // Add a very coarse dependency enforcing sequential ordering of subpasses
            if (subpassNdx > 0)
            {
                static const VkAccessFlags accessAny =
                    VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                    VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
                const VkSubpassDependency dependency = {
                    subpassNdx - 1,                     // uint32_t                srcSubpass;
                    subpassNdx,                         // uint32_t                dstSubpass;
                    VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, // VkPipelineStageFlags    srcStageMask;
                    VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, // VkPipelineStageFlags    dstStageMask;
                    accessAny,                          // VkAccessFlags           srcAccessMask;
                    accessAny,                          // VkAccessFlags           dstAccessMask;
                    (VkDependencyFlags)0,               // VkDependencyFlags       dependencyFlags;
                };
                subpassDependencies.push_back(dependency);
            }
        }
        // add a final dependency to synchronize results for the copy commands that will follow the renderpass
        const VkSubpassDependency finalDependency = {
            numSubpasses - 1,    // uint32_t                srcSubpass;
            VK_SUBPASS_EXTERNAL, // uint32_t                dstSubpass;
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, // VkPipelineStageFlags    srcStageMask;
            VK_PIPELINE_STAGE_TRANSFER_BIT,                // VkPipelineStageFlags    dstStageMask;
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags           srcAccessMask;
            VK_ACCESS_TRANSFER_READ_BIT,                      // VkAccessFlags           dstAccessMask;
            (VkDependencyFlags)0,                             // VkDependencyFlags       dependencyFlags;
        };
        subpassDependencies.push_back(finalDependency);

        const VkRenderPassCreateInfo renderPassInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,              // VkStructureType sType;
            nullptr,                                                // const void* pNext;
            (VkRenderPassCreateFlags)0,                             // VkRenderPassCreateFlags flags;
            static_cast<uint32_t>(m_attachmentDescriptions.size()), // uint32_t attachmentCount;
            dataOrNullPtr(m_attachmentDescriptions),                // const VkAttachmentDescription* pAttachments;
            static_cast<uint32_t>(subpassDescriptions.size()),      // uint32_t subpassCount;
            dataOrNullPtr(subpassDescriptions),                     // const VkSubpassDescription* pSubpasses;
            static_cast<uint32_t>(subpassDependencies.size()),      // uint32_t dependencyCount;
            dataOrNullPtr(subpassDependencies)                      // const VkSubpassDependency* pDependencies;
        };

        m_renderPass = RenderPassWrapper(pipelineConstructionType, vk, device, &renderPassInfo);
        m_renderPass.createFramebuffer(vk, device, static_cast<uint32_t>(m_attachments.size()), dataOrNullPtr(m_images),
                                       dataOrNullPtr(m_attachments), framebufferSize.x(), framebufferSize.y());
    }

    const RenderPassWrapper &getRenderPassWrapper(void) const
    {
        return m_renderPass;
    }

    VkRenderPass getRenderPass(void) const
    {
        return *m_renderPass;
    }

    VkFramebuffer getFramebuffer(void) const
    {
        return m_renderPass.getFramebuffer();
    }

    void recordBeginRenderPass(const DeviceInterface &vk, const VkCommandBuffer cmdBuffer, const VkRect2D &renderArea,
                               const VkSubpassContents subpassContents, bool useStdLocations) const
    {
        const VkRenderPassSampleLocationsBeginInfoEXT renderPassSampleLocationsBeginInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_SAMPLE_LOCATIONS_BEGIN_INFO_EXT,
            nullptr,
            de::sizeU32(m_attachmentSampleLocations),
            de::dataOrNull(m_attachmentSampleLocations),
            de::sizeU32(m_subpassSampleLocations),
            de::dataOrNull(m_subpassSampleLocations),
        };
        const auto pLocationsBeginInfo = (useStdLocations ? nullptr : &renderPassSampleLocationsBeginInfo);
        m_renderPass.begin(vk, cmdBuffer, renderArea, static_cast<uint32_t>(m_clearValues.size()),
                           dataOrNullPtr(m_clearValues), subpassContents, pLocationsBeginInfo);
    }

    void nextSubpass(const DeviceInterface &vk, const VkCommandBuffer cmdBuffer,
                     const VkSubpassContents subpassContents) const
    {
        m_renderPass.nextSubpass(vk, cmdBuffer, subpassContents);
    }

    void endRenderPass(const DeviceInterface &vk, const VkCommandBuffer cmdBuffer) const
    {
        m_renderPass.end(vk, cmdBuffer);
    }

private:
    struct SubpassDescription
    {
        std::vector<VkAttachmentReference> inputAttachmentReferences;
        std::vector<VkAttachmentReference> colorAttachmentReferences;
        std::vector<VkAttachmentReference> resolveAttachmentReferences;
        std::vector<VkAttachmentReference> depthStencilAttachmentReferences;
        std::vector<uint32_t> preserveAttachmentReferences;
    };

    std::vector<SubpassDescription> m_subpasses;
    std::vector<VkImage> m_images;
    std::vector<VkImageView> m_attachments;
    std::vector<VkAttachmentDescription> m_attachmentDescriptions;
    std::vector<VkClearValue> m_clearValues;
    std::vector<VkAttachmentSampleLocationsEXT> m_attachmentSampleLocations;
    std::vector<VkSubpassSampleLocationsEXT> m_subpassSampleLocations;
    RenderPassWrapper m_renderPass;

    // No copying allowed
    RenderTarget(const RenderTarget &);
    RenderTarget &operator=(const RenderTarget &);
};

void recordImageBarrier(const DeviceInterface &vk, const VkCommandBuffer cmdBuffer, const VkImage image,
                        const VkImageAspectFlags aspect, const VkPipelineStageFlags srcStageMask,
                        const VkPipelineStageFlags dstStageMask, const VkAccessFlags srcAccessMask,
                        const VkAccessFlags dstAccessMask, const VkImageLayout oldLayout, const VkImageLayout newLayout,
                        const VkSampleLocationsInfoEXT *pSampleLocationsInfo = nullptr)
{
    const VkImageMemoryBarrier barrier = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,            // VkStructureType            sType;
        pSampleLocationsInfo,                              // const void*                pNext;
        srcAccessMask,                                     // VkAccessFlags              srcAccessMask;
        dstAccessMask,                                     // VkAccessFlags              dstAccessMask;
        oldLayout,                                         // VkImageLayout              oldLayout;
        newLayout,                                         // VkImageLayout              newLayout;
        VK_QUEUE_FAMILY_IGNORED,                           // uint32_t                   srcQueueFamilyIndex;
        VK_QUEUE_FAMILY_IGNORED,                           // uint32_t                   dstQueueFamilyIndex;
        image,                                             // VkImage                    image;
        makeImageSubresourceRange(aspect, 0u, 1u, 0u, 1u), // VkImageSubresourceRange    subresourceRange;
    };

    vk.cmdPipelineBarrier(cmdBuffer, srcStageMask, dstStageMask, (VkDependencyFlags)0, 0u, nullptr, 0u, nullptr, 1u,
                          &barrier);
}

void recordWaitEventWithImage(const DeviceInterface &vk, const VkCommandBuffer cmdBuffer, const VkEvent event,
                              const VkImage image, const VkImageAspectFlags aspect,
                              const VkPipelineStageFlags srcStageMask, const VkPipelineStageFlags dstStageMask,
                              const VkAccessFlags srcAccessMask, const VkAccessFlags dstAccessMask,
                              const VkImageLayout oldLayout, const VkImageLayout newLayout,
                              const VkSampleLocationsInfoEXT *pSampleLocationsInfo = nullptr)
{
    const VkImageMemoryBarrier barrier = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,            // VkStructureType            sType;
        pSampleLocationsInfo,                              // const void*                pNext;
        srcAccessMask,                                     // VkAccessFlags              srcAccessMask;
        dstAccessMask,                                     // VkAccessFlags              dstAccessMask;
        oldLayout,                                         // VkImageLayout              oldLayout;
        newLayout,                                         // VkImageLayout              newLayout;
        VK_QUEUE_FAMILY_IGNORED,                           // uint32_t                   srcQueueFamilyIndex;
        VK_QUEUE_FAMILY_IGNORED,                           // uint32_t                   dstQueueFamilyIndex;
        image,                                             // VkImage                    image;
        makeImageSubresourceRange(aspect, 0u, 1u, 0u, 1u), // VkImageSubresourceRange    subresourceRange;
    };

    vk.cmdWaitEvents(cmdBuffer,    // VkCommandBuffer                             commandBuffer,
                     1u,           // uint32_t                                    eventCount,
                     &event,       // const VkEvent*                              pEvents,
                     srcStageMask, // VkPipelineStageFlags                        srcStageMask,
                     dstStageMask, // VkPipelineStageFlags                        dstStageMask,
                     0u,           // uint32_t                                    memoryBarrierCount,
                     nullptr,      // const VkMemoryBarrier*                      pMemoryBarriers,
                     0u,           // uint32_t                                    bufferMemoryBarrierCount,
                     nullptr,      // const VkBufferMemoryBarrier*                pBufferMemoryBarriers,
                     1u,           // uint32_t                                    imageMemoryBarrierCount,
                     &barrier);    // const VkImageMemoryBarrier*                 pImageMemoryBarriers);
}

void recordCopyImageToBuffer(const DeviceInterface &vk, const VkCommandBuffer cmdBuffer, const UVec2 &imageSize,
                             const VkImage srcImage, const VkBuffer dstBuffer,
                             const VkImageLayout layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
{
    // Image read barrier
    {
        const VkImageMemoryBarrier barrier = {
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
            nullptr,                                // const void* pNext;
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,   // VkAccessFlags srcAccessMask;
            VK_ACCESS_TRANSFER_READ_BIT,            // VkAccessFlags dstAccessMask;
            layout,                                 // VkImageLayout oldLayout;
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,   // VkImageLayout newLayout;
            VK_QUEUE_FAMILY_IGNORED,                // uint32_t     srcQueueFamilyIndex;
            VK_QUEUE_FAMILY_IGNORED,                // uint32_t     dstQueueFamilyIndex;
            srcImage,                               // VkImage image;
            makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u,
                                      1u) // VkImageSubresourceRange subresourceRange;
        };
        vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                              (VkDependencyFlags)0, 0u, nullptr, 0u, nullptr, 1u, &barrier);
    }
    // Color/Resolve image -> host buffer
    {
        const VkBufferImageCopy region = {
            0ull, // VkDeviceSize                bufferOffset;
            0u,   // uint32_t                    bufferRowLength;
            0u,   // uint32_t                    bufferImageHeight;
            makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u,
                                       1u),                 // VkImageSubresourceLayers    imageSubresource;
            makeOffset3D(0, 0, 0),                          // VkOffset3D                  imageOffset;
            makeExtent3D(imageSize.x(), imageSize.y(), 1u), // VkExtent3D                  imageExtent;
        };

        vk.cmdCopyImageToBuffer(cmdBuffer, srcImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dstBuffer, 1u, &region);
    }
    // Buffer write barrier
    {
        const VkBufferMemoryBarrier barrier = {
            VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType    sType;
            nullptr,                                 // const void*        pNext;
            VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags      srcAccessMask;
            VK_ACCESS_HOST_READ_BIT,                 // VkAccessFlags      dstAccessMask;
            VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           srcQueueFamilyIndex;
            VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           dstQueueFamilyIndex;
            dstBuffer,                               // VkBuffer           buffer;
            0ull,                                    // VkDeviceSize       offset;
            VK_WHOLE_SIZE,                           // VkDeviceSize       size;
        };

        vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                              (VkDependencyFlags)0, 0u, nullptr, 1u, &barrier, 0u, nullptr);
    }
}

void recordClearAttachments(const DeviceInterface &vk, const VkCommandBuffer cmdBuffer, const uint32_t colorAttachment,
                            const VkClearValue &colorClearValue, const VkImageAspectFlags depthStencilAspect,
                            const VkClearValue &depthStencilClearValue, const VkRect2D &clearRect)
{
    std::vector<VkClearAttachment> attachments;

    const VkClearRect rect = {
        clearRect, // VkRect2D    rect;
        0u,        // uint32_t    baseArrayLayer;
        1u,        // uint32_t    layerCount;
    };

    // Clear color
    {
        const VkClearAttachment attachment = {
            VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags    aspectMask;
            colorAttachment,           // uint32_t              colorAttachment;
            colorClearValue,           // VkClearValue          clearValue;
        };
        attachments.push_back(attachment);
    }

    if ((depthStencilAspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) != 0u)
    {
        const VkClearAttachment attachment = {
            depthStencilAspect,     // VkImageAspectFlags    aspectMask;
            VK_ATTACHMENT_UNUSED,   // uint32_t              colorAttachment;
            depthStencilClearValue, // VkClearValue          clearValue;
        };
        attachments.push_back(attachment);
    }

    vk.cmdClearAttachments(cmdBuffer, static_cast<uint32_t>(attachments.size()), dataOrNullPtr(attachments), 1u, &rect);
}

//! Suitable for executing in a render pass, no queries
void beginSecondaryCommandBuffer(const DeviceInterface &vk, const VkCommandBuffer commandBuffer,
                                 const RenderPassWrapper &renderPass, const uint32_t subpass,
                                 const VkSampleCountFlagBits samples, const PipelineConstructionType pct)
{
    DE_UNREF(samples);
    DE_UNREF(pct);
    VkCommandBufferInheritanceInfo inheritanceInfo = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, // VkStructureType                  sType;
        nullptr,                                           // const void*                      pNext;
        *renderPass,                                       // VkRenderPass                     renderPass;
        subpass,                                           // uint32_t                         subpass;
        renderPass.getFramebuffer(),                       // VkFramebuffer                    framebuffer;
        VK_FALSE,                                          // VkBool32                         occlusionQueryEnable;
        (VkQueryControlFlags)0,                            // VkQueryControlFlags              queryFlags;
        (VkQueryPipelineStatisticFlags)0,                  // VkQueryPipelineStatisticFlags    pipelineStatistics;
    };

    const VkCommandBufferBeginInfo beginInfo = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, // VkStructureType                          sType;
        nullptr,                                     // const void*                              pNext;
        (VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT |
         VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT), // VkCommandBufferUsageFlags                flags;
        &inheritanceInfo, // const VkCommandBufferInheritanceInfo*    pInheritanceInfo;
    };

#ifndef CTS_USES_VULKANSC
    vk::VkCommandBufferInheritanceRenderingInfo inheritanceRenderingInfo = vk::initVulkanStructure();
    inheritanceRenderingInfo.flags                                       = (VkRenderingFlags)0u;
    inheritanceRenderingInfo.viewMask                                    = 0x0;
    inheritanceRenderingInfo.rasterizationSamples                        = samples;
    std::vector<vk::VkFormat> colorFormats;
    if (isConstructionTypeShaderObject(pct))
    {
        renderPass.fillInheritanceRenderingInfo(subpass, &colorFormats, &inheritanceRenderingInfo);
        inheritanceInfo.pNext = &inheritanceRenderingInfo;
    }
#endif

    VK_CHECK(vk.beginCommandBuffer(commandBuffer, &beginInfo));
}

//! Verify results of a VkPhysicalDeviceSampleLocationsPropertiesEXT query with VkPhysicalDeviceProperties2KHR
tcu::TestStatus testQuerySampleLocationProperties(Context &context)
{
    const VkPhysicalDeviceSampleLocationsPropertiesEXT sampleLocationsProperties =
        getSampleLocationsPropertiesEXT(context);

    context.getTestContext().getLog() << tcu::TestLog::Section("VkPhysicalDeviceSampleLocationsPropertiesEXT",
                                                               "Query results")
                                      << tcu::TestLog::Message << sampleLocationsProperties << tcu::TestLog::EndMessage
                                      << tcu::TestLog::EndSection;

    const VkSampleCountFlags allowedSampleCounts =
        (VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_2_BIT | VK_SAMPLE_COUNT_4_BIT | VK_SAMPLE_COUNT_8_BIT |
         VK_SAMPLE_COUNT_16_BIT | VK_SAMPLE_COUNT_32_BIT | VK_SAMPLE_COUNT_64_BIT);

    if ((sampleLocationsProperties.sampleLocationSampleCounts & allowedSampleCounts) == 0)
    {
        TCU_FAIL("VkPhysicalDeviceSampleLocationsPropertiesEXT: sampleLocationSampleCounts should specify at least one "
                 "MSAA sample count");
    }

    if (sampleLocationsProperties.maxSampleLocationGridSize.width == 0u ||
        sampleLocationsProperties.maxSampleLocationGridSize.height == 0u ||
        sampleLocationsProperties.maxSampleLocationGridSize.width >
            16384u || // max not specified, but try to catch nonsense values like -1
        sampleLocationsProperties.maxSampleLocationGridSize.height > 16384u)
    {
        TCU_FAIL("VkPhysicalDeviceSampleLocationsPropertiesEXT: maxSampleLocationGridSize must be at least (1,1) size");
    }

    for (int i = 0; i < 2; ++i)
    {
        if (sampleLocationsProperties.sampleLocationCoordinateRange[i] < 0.0f ||
            sampleLocationsProperties.sampleLocationCoordinateRange[i] > 1.0f)
        {
            TCU_FAIL("VkPhysicalDeviceSampleLocationsPropertiesEXT: sampleLocationCoordinateRange[] values must be in "
                     "[0, 1] range");
        }
    }

    if (sampleLocationsProperties.sampleLocationSubPixelBits == 0u ||
        sampleLocationsProperties.sampleLocationSubPixelBits >
            64u) // max not specified, but try to catch nonsense values
    {
        TCU_FAIL("VkPhysicalDeviceSampleLocationsPropertiesEXT: sampleLocationSubPixelBits should be greater than 0");
    }

    return tcu::TestStatus::pass("Pass");
}

//! Verify results of vkGetPhysicalDeviceMultisamplePropertiesEXT queries
tcu::TestStatus testQueryMultisampleProperties(Context &context)
{
    const InstanceInterface &vki          = context.getInstanceInterface();
    const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();
    tcu::TestLog &log                     = context.getTestContext().getLog();

    const VkPhysicalDeviceSampleLocationsPropertiesEXT sampleLocationsProperties =
        getSampleLocationsPropertiesEXT(context);

    const VkSampleCountFlagBits sampleCountRange[] = {
        VK_SAMPLE_COUNT_1_BIT,  VK_SAMPLE_COUNT_2_BIT,  VK_SAMPLE_COUNT_4_BIT,  VK_SAMPLE_COUNT_8_BIT,
        VK_SAMPLE_COUNT_16_BIT, VK_SAMPLE_COUNT_32_BIT, VK_SAMPLE_COUNT_64_BIT,
    };

    bool allOk = true;

    for (const VkSampleCountFlagBits *pLoopNumSamples = sampleCountRange;
         pLoopNumSamples < DE_ARRAY_END(sampleCountRange); ++pLoopNumSamples)
    {
        VkMultisamplePropertiesEXT multisampleProperties = {
            VK_STRUCTURE_TYPE_MULTISAMPLE_PROPERTIES_EXT, // VkStructureType    sType;
            nullptr,                                      // void*              pNext;
            VkExtent2D(),                                 // VkExtent2D         maxSampleLocationGridSize;
        };

        vki.getPhysicalDeviceMultisamplePropertiesEXT(physicalDevice, *pLoopNumSamples, &multisampleProperties);

        log << tcu::TestLog::Section("getPhysicalDeviceMultisamplePropertiesEXT", "Query results")
            << tcu::TestLog::Message << "Sample count: " << *pLoopNumSamples << tcu::TestLog::EndMessage
            << tcu::TestLog::Message << multisampleProperties << tcu::TestLog::EndMessage;

        const bool isSupportedSampleCount =
            (*pLoopNumSamples & sampleLocationsProperties.sampleLocationSampleCounts) != 0;

        if (isSupportedSampleCount)
        {
            if (!(multisampleProperties.maxSampleLocationGridSize.width >=
                      sampleLocationsProperties.maxSampleLocationGridSize.width &&
                  multisampleProperties.maxSampleLocationGridSize.height >=
                      sampleLocationsProperties.maxSampleLocationGridSize.height))
            {
                allOk = false;
                log << tcu::TestLog::Message
                    << "FAIL: Grid size should be the same or larger than "
                       "VkPhysicalDeviceSampleLocationsPropertiesEXT::maxSampleLocationGridSize"
                    << tcu::TestLog::EndMessage;
            }
        }
        else
        {
            if (!(multisampleProperties.maxSampleLocationGridSize.width == 0u &&
                  multisampleProperties.maxSampleLocationGridSize.height == 0u))
            {
                allOk = false;
                log << tcu::TestLog::Message << "FAIL: Expected (0, 0) grid size" << tcu::TestLog::EndMessage;
            }
        }

        log << tcu::TestLog::EndSection;
    }

    if (!allOk)
        TCU_FAIL("Some values were incorrect");

    return tcu::TestStatus::pass("Pass");
}

// These tests only use a color attachment and focus on per-sample data
namespace VerifySamples
{

//! Data layout used in verify sample locations and interpolation cases
namespace SampleDataSSBO
{

static VkDeviceSize STATIC_SIZE = 6 * sizeof(uint32_t);

static UVec2 &renderSize(void *const basePtr)
{
    return *reinterpret_cast<UVec2 *>(static_cast<uint8_t *>(basePtr) + 0 * sizeof(uint32_t));
}
static UVec2 &gridSize(void *const basePtr)
{
    return *reinterpret_cast<UVec2 *>(static_cast<uint8_t *>(basePtr) + 2 * sizeof(uint32_t));
}
static uint32_t &samplesPerPixel(void *const basePtr)
{
    return *reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(basePtr) + 4 * sizeof(uint32_t));
}

template <typename T>
static T *sampleData(void *const basePtr)
{
    DE_STATIC_ASSERT(sizeof(T) == sizeof(Vec2));
    return reinterpret_cast<T *>(static_cast<uint8_t *>(basePtr) + STATIC_SIZE);
}

} // namespace SampleDataSSBO

enum TestOptionFlagBits
{
    TEST_OPTION_DYNAMIC_STATE_BIT             = (1 << 0), //!< Use dynamic pipeline state to pass in sample locations
    TEST_OPTION_CLOSELY_PACKED_BIT            = (1 << 1), //!< Place samples as close as possible to each other
    TEST_OPTION_FRAGMENT_SHADING_RATE_BIT     = (1 << 2), //!< Use VK_KHR_fragment_shading_rate
    TEST_OPTION_VARIABLE_SAMPLE_LOCATIONS_BIT = (1 << 3), //!< Use variable sample locations
    TEST_OPTION_STD_SAMPLE_LOCATIONS_BIT      = (1 << 4), //!< Use std sample locations. Incompatible with all but FSR.
};
typedef uint32_t TestOptionFlags;

struct TestParams
{
    PipelineConstructionType pipelineConstructionType;
    VkSampleCountFlagBits numSamples;
    TestOptionFlags options;

    bool useStdLocations() const
    {
        return (options & TEST_OPTION_STD_SAMPLE_LOCATIONS_BIT);
    }
};

void checkSupportVerifyTests(Context &context, const TestParams params)
{
    const bool useStdLocations = params.useStdLocations();

    checkSupportSampleLocations(context, useStdLocations);

    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SAMPLE_RATE_SHADING);

    if ((context.getDeviceProperties().limits.framebufferColorSampleCounts & params.numSamples) == 0u)
        TCU_THROW(NotSupportedError, "framebufferColorSampleCounts: sample count not supported");

    if (!useStdLocations &&
        (getSampleLocationsPropertiesEXT(context).sampleLocationSampleCounts & params.numSamples) == 0u)
        TCU_THROW(NotSupportedError, "VkPhysicalDeviceSampleLocationsPropertiesEXT: sample count not supported");

    if (TEST_OPTION_FRAGMENT_SHADING_RATE_BIT & params.options)
        checkFragmentShadingRateRequirements(context, params.numSamples);

    if (TEST_OPTION_VARIABLE_SAMPLE_LOCATIONS_BIT & params.options &&
        !getSampleLocationsPropertiesEXT(context).variableSampleLocations)
        TCU_THROW(NotSupportedError,
                  "VkPhysicalDeviceSampleLocationsPropertiesEXT: variableSampleLocations not supported");

    checkPipelineConstructionRequirements(context.getInstanceInterface(), context.getPhysicalDevice(),
                                          params.pipelineConstructionType);
}

void checkSupportVerifyTestsPrimID(Context &context, const TestParams params)
{
    // Some tests use gl_PrimitiveID from the fragment shader, which requires the Geometry capability.
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_GEOMETRY_SHADER);
    checkSupportVerifyTests(context, params);
}

std::string declareSampleDataSSBO(void)
{
    std::ostringstream str;
    str << "layout(set = 0, binding = 0, std430) readonly buffer SampleData {\n" // make sure this matches SampleDataSSBO definition
        << "    uvec2 renderSize;\n"
        << "    uvec2 gridSize;\n"
        << "    uint  samplesPerPixel;\n"
        << "          // padding 1-uint size;\n"
        << "    vec2  data[];\n"
        << "} sb_data;\n";
    return str.str();
}

void addProgramsVerifyLocationGeometry(SourceCollections &programCollection, const TestParams)
{
    // Vertex shader
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) in vec4 in_position;\n"
            << "\n"
            << "out gl_PerVertex {\n"
            << "    vec4 gl_Position;\n"
            << "};\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    gl_Position = in_position;\n"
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
            << declareSampleDataSSBO() << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    uvec2 fragCoord = uvec2(gl_FragCoord.xy);\n"
            << "    uint  index     = (fragCoord.y * sb_data.renderSize.x + fragCoord.x) * sb_data.samplesPerPixel + "
               "gl_SampleID;\n"
            << "\n"
            << "    if (gl_PrimitiveID == index)\n"
            << "        o_color = vec4(0.0, 1.0, 0.0, 1.0);\n"
            << "    else\n"
            << "        o_color = vec4(1.0, 0.0, 0.0, 1.0);\n"
            << "}\n";

        programCollection.glslSources.add("frag") << glu::FragmentSource(src.str());
    }
}

void addProgramsVerifyInterpolation(SourceCollections &programCollection, const TestParams)
{
    // Vertex shader
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) in  vec4 in_position;\n"
            << "layout(location = 0) out vec2 o_position;\n"
            << "\n"
            << "out gl_PerVertex {\n"
            << "    vec4 gl_Position;\n"
            << "};\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    gl_Position = in_position;\n"
            << "    o_position  = in_position.xy;\n" // user-data that will be interpolated
            << "}\n";

        programCollection.glslSources.add("vert") << glu::VertexSource(src.str());
    }

    // Fragment shader
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) sample in  vec2 in_value;\n"
            << "layout(location = 0)        out vec4 o_color;\n"
            << "\n"
            << declareSampleDataSSBO() << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    uvec2 fragCoord         = uvec2(gl_FragCoord.xy);\n"
            << "    uint  index             = (fragCoord.y * sb_data.renderSize.x + fragCoord.x) * "
               "sb_data.samplesPerPixel + gl_SampleID;\n"
            << "    vec2  diff              = abs(sb_data.data[index] - in_value);\n"
            << "    vec2  threshold         = vec2(0.002);\n"
            << "\n"
            << "    if (all(lessThan(diff, threshold)))\n"
            << "        o_color = vec4(0.0, 1.0, 0.0, 1.0);\n"
            << "    else\n"
            << "        o_color = vec4(1.0, 0.0, 0.0, 1.0);\n"
            << "}\n";

        programCollection.glslSources.add("frag") << glu::FragmentSource(src.str());
    }
}

class TestBase : public TestInstance
{
public:
    TestBase(Context &context, const TestParams params)
        : TestInstance(context)
        , m_params(params)
        , m_sampleLocationsProperties(params.useStdLocations() ? initVulkanStructure() :
                                                                 getSampleLocationsPropertiesEXT(context))
        , m_colorFormat(VK_FORMAT_R8G8B8A8_UNORM)
        , m_numVertices(0)
        , m_currentGridNdx(0)
    {
        if (params.useStdLocations())
            m_gridSizes.push_back(UVec2(1u, 1u));
        else
        {
            VkMultisamplePropertiesEXT multisampleProperties = {
                VK_STRUCTURE_TYPE_MULTISAMPLE_PROPERTIES_EXT, // VkStructureType    sType;
                nullptr,                                      // void*              pNext;
                VkExtent2D(),                                 // VkExtent2D         maxSampleLocationGridSize;
            };

            m_context.getInstanceInterface().getPhysicalDeviceMultisamplePropertiesEXT(
                m_context.getPhysicalDevice(), m_params.numSamples, &multisampleProperties);

            // Generate grid size combinations
            for (uint32_t y = multisampleProperties.maxSampleLocationGridSize.height; y >= 1u; y >>= 1)
                for (uint32_t x = multisampleProperties.maxSampleLocationGridSize.width; x >= 1u; x >>= 1)
                {
                    DE_ASSERT(multisampleProperties.maxSampleLocationGridSize.width % x == 0u);
                    DE_ASSERT(multisampleProperties.maxSampleLocationGridSize.height % y == 0u);
                    m_gridSizes.push_back(UVec2(x, y));
                }
        }
    }

    tcu::TestStatus iterate(void)
    {
        // Will be executed several times, for all possible pixel grid sizes
        if (!(currentGridSize().x() >= 1 && currentGridSize().y() >= 1))
            TCU_FAIL("maxSampleLocationGridSize is invalid");

        // Prepare the pixel grid
        {
            const uint32_t pixelGridRepetitions =
                2; // just to make sure the pattern is consistently applied across the framebuffer
            m_renderSize =
                UVec2(pixelGridRepetitions * currentGridSize().x(), pixelGridRepetitions * currentGridSize().y());
            m_pixelGrid =
                MovePtr<MultisamplePixelGrid>(new MultisamplePixelGrid(currentGridSize(), m_params.numSamples));

            if ((m_params.options & TEST_OPTION_STD_SAMPLE_LOCATIONS_BIT) != 0u)
                fillSampleLocationsStd(*m_pixelGrid);
            else
            {
                if ((m_params.options & TEST_OPTION_CLOSELY_PACKED_BIT) != 0u)
                    fillSampleLocationsPacked(*m_pixelGrid, m_sampleLocationsProperties.sampleLocationSubPixelBits);
                else
                    fillSampleLocationsRandom(*m_pixelGrid, m_sampleLocationsProperties.sampleLocationSubPixelBits);
            }

            logPixelGrid(m_context.getTestContext().getLog(), m_sampleLocationsProperties, *m_pixelGrid);
        }

        // Create images
        {
            const DeviceInterface &vk = m_context.getDeviceInterface();
            const VkDevice device     = m_context.getDevice();
            Allocator &allocator      = m_context.getDefaultAllocator();

            // Images and staging buffers

            const VkImageUsageFlags colorImageUsageFlags =
                (isMSAA() ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT :
                            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

            m_colorImage      = makeImage(vk, device, (VkImageCreateFlags)0, m_colorFormat, m_renderSize,
                                          m_params.numSamples, colorImageUsageFlags);
            m_colorImageAlloc = bindImage(vk, device, allocator, *m_colorImage, MemoryRequirement::Any);
            m_colorImageView  = makeImageView(vk, device, *m_colorImage, VK_IMAGE_VIEW_TYPE_2D, m_colorFormat,
                                              makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u));

            m_resolveImage =
                makeImage(vk, device, (VkImageCreateFlags)0, m_colorFormat, m_renderSize, VK_SAMPLE_COUNT_1_BIT,
                          VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            m_resolveImageAlloc = bindImage(vk, device, allocator, *m_resolveImage, MemoryRequirement::Any);
            m_resolveImageView  = makeImageView(vk, device, *m_resolveImage, VK_IMAGE_VIEW_TYPE_2D, m_colorFormat,
                                                makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u));

            const VkDeviceSize colorBufferSize =
                m_renderSize.x() * m_renderSize.y() * tcu::getPixelSize(mapVkFormat(m_colorFormat));
            m_colorBuffer      = makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            m_colorBufferAlloc = bindBuffer(vk, device, allocator, *m_colorBuffer, MemoryRequirement::HostVisible);
        }

        if (!testPixelGrid())
            TCU_FAIL("Fail");

        if (shrinkCurrentGrid())
            return tcu::TestStatus::incomplete();
        else
            return tcu::TestStatus::pass("Pass");
    }

protected:
    //! Return true if the test passed the current grid size
    virtual bool testPixelGrid(void) = 0;

    const UVec2 &currentGridSize(void)
    {
        return m_gridSizes[m_currentGridNdx];
    }

    //! Return false if the grid is already at (1, 1) size
    bool shrinkCurrentGrid(void)
    {
        if (m_gridSizes.size() <= m_currentGridNdx + 1)
            return false;

        ++m_currentGridNdx;
        return true;
    }

    bool isMSAA(void) const
    {
        return (m_params.numSamples != VK_SAMPLE_COUNT_1_BIT);
    }

    void drawSinglePass(const VertexInputConfig vertexInputConfig)
    {
        DE_ASSERT(m_descriptorSetLayout);

        const InstanceInterface &vki          = m_context.getInstanceInterface();
        const DeviceInterface &vk             = m_context.getDeviceInterface();
        const VkPhysicalDevice physicalDevice = m_context.getPhysicalDevice();
        const VkDevice device                 = m_context.getDevice();
        const VkViewport viewport             = makeViewport(m_renderSize);
        const VkRect2D renderArea             = makeRect2D(m_renderSize);
        const VkRect2D scissor                = makeRect2D(m_renderSize);
        const bool useStdLocations            = (m_params.options & TEST_OPTION_STD_SAMPLE_LOCATIONS_BIT);
        const ShaderWrapper vertexModule(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("vert"), 0u));
        const ShaderWrapper fragmentModule(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("frag"), 0u));
        const PipelineLayoutWrapper pipelineLayout(m_params.pipelineConstructionType, vk, device,
                                                   *m_descriptorSetLayout);

        const bool useDynamicStateSampleLocations = ((m_params.options & TEST_OPTION_DYNAMIC_STATE_BIT) != 0u);
        const bool useFragmentShadingRate         = ((m_params.options & TEST_OPTION_FRAGMENT_SHADING_RATE_BIT) != 0u);
        const VkSampleLocationsInfoEXT sampleLocationsInfo = makeSampleLocationsInfo(*m_pixelGrid);

        RenderTarget rt;

        rt.addAttachment(*m_colorImage,                            // VkImage                        image,
                         *m_colorImageView,                        // VkImageView                    imageView,
                         (VkAttachmentDescriptionFlags)0,          // VkAttachmentDescriptionFlags    flags,
                         m_colorFormat,                            // VkFormat                        format,
                         m_params.numSamples,                      // VkSampleCountFlagBits        numSamples,
                         VK_ATTACHMENT_LOAD_OP_CLEAR,              // VkAttachmentLoadOp            loadOp,
                         VK_ATTACHMENT_STORE_OP_STORE,             // VkAttachmentStoreOp            storeOp,
                         VK_ATTACHMENT_LOAD_OP_DONT_CARE,          // VkAttachmentLoadOp            stencilLoadOp,
                         VK_ATTACHMENT_STORE_OP_DONT_CARE,         // VkAttachmentStoreOp            stencilStoreOp,
                         VK_IMAGE_LAYOUT_UNDEFINED,                // VkImageLayout                initialLayout,
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout                finalLayout,
                         makeClearValueColor(CLEAR_COLOR_0));      // VkClearValue                    clearValue,

        rt.addAttachment(*m_resolveImage,                          // VkImage                        image
                         *m_resolveImageView,                      // VkImageView                    imageView,
                         (VkAttachmentDescriptionFlags)0,          // VkAttachmentDescriptionFlags   flags,
                         m_colorFormat,                            // VkFormat                       format,
                         VK_SAMPLE_COUNT_1_BIT,                    // VkSampleCountFlagBits          numSamples,
                         VK_ATTACHMENT_LOAD_OP_DONT_CARE,          // VkAttachmentLoadOp             loadOp,
                         VK_ATTACHMENT_STORE_OP_STORE,             // VkAttachmentStoreOp            storeOp,
                         VK_ATTACHMENT_LOAD_OP_DONT_CARE,          // VkAttachmentLoadOp             stencilLoadOp,
                         VK_ATTACHMENT_STORE_OP_DONT_CARE,         // VkAttachmentStoreOp            stencilStoreOp,
                         VK_IMAGE_LAYOUT_UNDEFINED,                // VkImageLayout                  initialLayout,
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout                  finalLayout,
                         VkClearValue());                          // VkClearValue                   clearValue,

        if (isMSAA())
        {
            // VUID-vkCmdBindPipeline-variableSampleLocations-01525
            if (!useStdLocations)
            {
                rt.addSubpassColorAttachmentWithResolve(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 1u,
                                                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, &sampleLocationsInfo);
            }
            else
            {
                rt.addSubpassColorAttachmentWithResolve(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 1u,
                                                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            }
        }
        else
        {
            // VUID-vkCmdBindPipeline-variableSampleLocations-01525
            if (!useStdLocations)
            {
                rt.addSubpassColorAttachment(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, &sampleLocationsInfo);
            }
            else
            {
                rt.addSubpassColorAttachment(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            }
        }

        rt.bake(vk, device, m_params.pipelineConstructionType, m_renderSize);

        GraphicsPipelineWrapper pipeline(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                         m_params.pipelineConstructionType);

        if (useDynamicStateSampleLocations)
        {
            DE_ASSERT(!useStdLocations);

            std::vector<VkDynamicState> dynamicState;
            dynamicState.push_back(VK_DYNAMIC_STATE_SAMPLE_LOCATIONS_EXT);

            preparePipelineWrapperSinglePassColor(
                pipeline, dynamicState, pipelineLayout, rt.getRenderPass(), vertexModule, fragmentModule, viewport,
                scissor, m_params.numSamples, /*use sample locations*/ true, makeEmptySampleLocationsInfo(),
                vertexInputConfig, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, useFragmentShadingRate, useStdLocations);
        }
        else
        {
            preparePipelineWrapperSinglePassColor(
                pipeline, std::vector<VkDynamicState>(), pipelineLayout, rt.getRenderPass(), vertexModule,
                fragmentModule, viewport, scissor, m_params.numSamples, /*use sample locations*/ true,
                sampleLocationsInfo, vertexInputConfig, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, useFragmentShadingRate,
                useStdLocations);
        }

        const Unique<VkCommandPool> cmdPool(createCommandPool(
            vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, m_context.getUniversalQueueFamilyIndex()));
        const Unique<VkCommandBuffer> cmdBuffer(makeCommandBuffer(vk, device, *cmdPool));

        beginCommandBuffer(vk, *cmdBuffer);

        rt.recordBeginRenderPass(vk, *cmdBuffer, renderArea, VK_SUBPASS_CONTENTS_INLINE, useStdLocations);

        vk.cmdBindVertexBuffers(*cmdBuffer, /*first binding*/ 0u, /*num bindings*/ 1u, &m_vertexBuffer.get(),
                                /*offsets*/ &ZERO);
        pipeline.bind(*cmdBuffer);

        if (useDynamicStateSampleLocations)
        {
            DE_ASSERT(!useStdLocations);
            vk.cmdSetSampleLocationsEXT(*cmdBuffer, &sampleLocationsInfo);
        }

        if (m_descriptorSet)
            vk.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipelineLayout, 0u, 1u,
                                     &m_descriptorSet.get(), 0u, nullptr);

        vk.cmdDraw(*cmdBuffer, m_numVertices, 1u, 0u, 0u);
        rt.endRenderPass(vk, *cmdBuffer);

        // Color/Resolve image -> host buffer
        {
            const VkImage sourceImage = (isMSAA() ? *m_resolveImage : *m_colorImage);

            recordCopyImageToBuffer(vk, *cmdBuffer, m_renderSize, sourceImage, *m_colorBuffer);
        }

        endCommandBuffer(vk, *cmdBuffer);
        submitCommandsAndWait(vk, device, m_context.getUniversalQueue(), *cmdBuffer);

        invalidateAlloc(vk, device, *m_colorBufferAlloc);
    }

    void createSampleDataBufferAndDescriptors(const VkDeviceSize bufferSize)
    {
        // Make sure the old descriptor set is destroyed before we destroy its pool
        m_descriptorSet = Move<VkDescriptorSet>();

        const DeviceInterface &vk = m_context.getDeviceInterface();
        const VkDevice device     = m_context.getDevice();
        Allocator &allocator      = m_context.getDefaultAllocator();

        m_sampleDataBuffer = makeBuffer(vk, device, bufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        m_sampleDataBufferAlloc =
            bindBuffer(vk, device, allocator, *m_sampleDataBuffer, MemoryRequirement::HostVisible);

        m_descriptorSetLayout = DescriptorSetLayoutBuilder()
                                    .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT)
                                    .build(vk, device);

        m_descriptorPool = DescriptorPoolBuilder()
                               .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
                               .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);

        m_descriptorSet = makeDescriptorSet(vk, device, *m_descriptorPool, *m_descriptorSetLayout);

        const VkDescriptorBufferInfo bufferDescriptorInfo =
            makeDescriptorBufferInfo(*m_sampleDataBuffer, 0ull, bufferSize);
        DescriptorSetUpdateBuilder()
            .writeSingle(*m_descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufferDescriptorInfo)
            .update(vk, device);

        SampleDataSSBO::renderSize(m_sampleDataBufferAlloc->getHostPtr())      = m_renderSize;
        SampleDataSSBO::gridSize(m_sampleDataBufferAlloc->getHostPtr())        = m_pixelGrid->size();
        SampleDataSSBO::samplesPerPixel(m_sampleDataBufferAlloc->getHostPtr()) = m_pixelGrid->samplesPerPixel();

        flushAlloc(vk, device, *m_sampleDataBufferAlloc);
    }

    template <typename Vertex>
    void createVertexBuffer(const std::vector<Vertex> &vertices)
    {
        const DeviceInterface &vk           = m_context.getDeviceInterface();
        const VkDevice device               = m_context.getDevice();
        Allocator &allocator                = m_context.getDefaultAllocator();
        const VkDeviceSize vertexBufferSize = static_cast<VkDeviceSize>(vertices.size() * sizeof(vertices[0]));

        m_numVertices       = static_cast<uint32_t>(vertices.size());
        m_vertexBuffer      = makeBuffer(vk, device, vertexBufferSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        m_vertexBufferAlloc = bindBuffer(vk, device, allocator, *m_vertexBuffer, MemoryRequirement::HostVisible);

        std::memcpy(m_vertexBufferAlloc->getHostPtr(), dataOrNullPtr(vertices),
                    static_cast<std::size_t>(vertexBufferSize));
        flushAlloc(vk, device, *m_vertexBufferAlloc);
    }

    const TestParams m_params;
    const VkPhysicalDeviceSampleLocationsPropertiesEXT m_sampleLocationsProperties;
    const VkFormat m_colorFormat;
    UVec2 m_renderSize;
    MovePtr<MultisamplePixelGrid> m_pixelGrid;
    uint32_t m_numVertices;
    Move<VkBuffer> m_vertexBuffer;
    MovePtr<Allocation> m_vertexBufferAlloc;
    Move<VkImage> m_colorImage;
    Move<VkImageView> m_colorImageView;
    MovePtr<Allocation> m_colorImageAlloc;
    Move<VkImage> m_resolveImage;
    Move<VkImageView> m_resolveImageView;
    MovePtr<Allocation> m_resolveImageAlloc;
    Move<VkBuffer> m_colorBuffer;
    MovePtr<Allocation> m_colorBufferAlloc;
    Move<VkBuffer> m_sampleDataBuffer;
    MovePtr<Allocation> m_sampleDataBufferAlloc;
    Move<VkDescriptorSetLayout> m_descriptorSetLayout;
    Move<VkDescriptorPool> m_descriptorPool;
    Move<VkDescriptorSet> m_descriptorSet;

private:
    uint32_t m_currentGridNdx;
    std::vector<UVec2> m_gridSizes;
};

//! Check that each custom sample has the expected position
class VerifyLocationTest : public TestBase
{
public:
    VerifyLocationTest(Context &context, const TestParams params) : TestBase(context, params)
    {
    }

    bool testPixelGrid(void)
    {
        // Create vertices
        {
            // For each sample location (in the whole framebuffer), create a sub-pixel triangle that contains it.
            // NDC viewport size is 2.0 in X and Y and NDC pixel width/height depends on the framebuffer resolution.
            const Vec2 pixelSize      = Vec2(2.0f) / m_renderSize.cast<float>();
            const auto isStdLocations = ((m_params.options & TEST_OPTION_STD_SAMPLE_LOCATIONS_BIT) != 0u);
            const uint32_t stdPrecision =
                static_cast<uint32_t>(std::log2(static_cast<float>(m_params.numSamples * 2u)) + 0.5f);
            const uint32_t subPixelBits =
                std::max(1u, (isStdLocations ? stdPrecision : m_sampleLocationsProperties.sampleLocationSubPixelBits));
            const Vec2 offset = pixelSize / UVec2(1u << subPixelBits).cast<float>();
            std::vector<Vec4> vertices;

            // Surround with a roughly centered triangle
            const float y1 = 0.5f * offset.y();
            const float y2 = 0.35f * offset.y();
            const float x1 = 0.5f * offset.x();

            const std::vector<Vec2> locations =
                genFramebufferSampleLocations(*m_pixelGrid, m_pixelGrid->size(), m_renderSize);
            for (std::vector<Vec2>::const_iterator iter = locations.begin(); iter != locations.end(); ++iter)
            {
                vertices.push_back(Vec4(iter->x(), iter->y() - y1, 0.0f, 1.0f));
                vertices.push_back(Vec4(iter->x() - x1, iter->y() + y2, 0.0f, 1.0f));
                vertices.push_back(Vec4(iter->x() + x1, iter->y() + y2, 0.0f, 1.0f));
            }

            createVertexBuffer(vertices);
        }

        createSampleDataBufferAndDescriptors(SampleDataSSBO::STATIC_SIZE); // no per-sample data used

        drawSinglePass(VERTEX_INPUT_VEC4); // sample locations are taken from the pixel grid

        // Verify

        const tcu::ConstPixelBufferAccess image(
            tcu::ConstPixelBufferAccess(mapVkFormat(m_colorFormat), tcu::IVec3(m_renderSize.x(), m_renderSize.y(), 1),
                                        m_colorBufferAlloc->getHostPtr()));

        return compareGreenImage(m_context.getTestContext().getLog(), "resolve0", "Resolved test image", image);
    }
};

//! Verify that vertex attributes are correctly interpolated at each custom sample location
class VerifyInterpolationTest : public TestBase
{
public:
    VerifyInterpolationTest(Context &context, const TestParams params) : TestBase(context, params)
    {
    }

    bool testPixelGrid(void)
    {
        createVertexBuffer(genVerticesFullQuad());

        // Create sample data SSBO
        {
            const uint32_t numSamples     = m_pixelGrid->samplesPerPixel();
            const uint32_t numDataEntries = numSamples * m_renderSize.x() * m_renderSize.y();
            const VkDeviceSize bufferSize = SampleDataSSBO::STATIC_SIZE + sizeof(Vec2) * numDataEntries;

            createSampleDataBufferAndDescriptors(bufferSize);

            Vec2 *const pSampleData = SampleDataSSBO::sampleData<Vec2>(m_sampleDataBufferAlloc->getHostPtr());
            const std::vector<Vec2> locations =
                genFramebufferSampleLocations(*m_pixelGrid, m_pixelGrid->size(), m_renderSize);

            // Fill SSBO with interpolated values (here: from -1.0 to 1.0 across the render area in both x and y)
            DE_ASSERT(locations.size() == numDataEntries);
            std::copy(locations.begin(), locations.end(), pSampleData);

            flushAlloc(m_context.getDeviceInterface(), m_context.getDevice(), *m_sampleDataBufferAlloc);
        }

        drawSinglePass(VERTEX_INPUT_VEC4_VEC4); // sample locations are taken from the pixel grid

        // Verify

        const tcu::ConstPixelBufferAccess image(
            tcu::ConstPixelBufferAccess(mapVkFormat(m_colorFormat), tcu::IVec3(m_renderSize.x(), m_renderSize.y(), 1),
                                        m_colorBufferAlloc->getHostPtr()));

        return compareGreenImage(m_context.getTestContext().getLog(), "resolve0", "Resolved test image", image);
    }
};

template <typename Test, typename ProgramsFunc>
void addCases(tcu::TestCaseGroup *group, const VkSampleCountFlagBits numSamples,
              PipelineConstructionType pipelineConstructionType, bool useFragmentShadingRate, bool useStdLocations,
              const ProgramsFunc initPrograms, bool usesPrimitiveID)
{
    TestParams params;
    std::memset(&params, 0, sizeof(params));

    params.pipelineConstructionType = pipelineConstructionType;
    params.numSamples               = numSamples;

    struct TestOptions
    {
        std::string testSuffix;
        TestOptionFlags testFlags;
    };

    std::vector<TestOptions> testOpts;

    uint32_t baseFlags = 0u;

    if (useFragmentShadingRate)
        baseFlags |= TEST_OPTION_FRAGMENT_SHADING_RATE_BIT;

    if (useStdLocations)
        baseFlags |= TEST_OPTION_STD_SAMPLE_LOCATIONS_BIT;

    if (!useStdLocations)
        testOpts.push_back(TestOptions{"", (baseFlags | TEST_OPTION_VARIABLE_SAMPLE_LOCATIONS_BIT)});
    testOpts.push_back(TestOptions{"_invariable", baseFlags});

    const auto supportCheck = (usesPrimitiveID ? checkSupportVerifyTestsPrimID : checkSupportVerifyTests);

    for (const auto &options : testOpts)
    {
        params.options = options.testFlags;

        addInstanceTestCaseWithPrograms<Test>(group, (getString(numSamples) + options.testSuffix).c_str(), supportCheck,
                                              initPrograms, params);

        if (!useStdLocations)
        {
            params.options |= TEST_OPTION_DYNAMIC_STATE_BIT;
            addInstanceTestCaseWithPrograms<Test>(group,
                                                  (getString(numSamples) + "_dynamic" + options.testSuffix).c_str(),
                                                  supportCheck, initPrograms, params);

            // This is redundant for single-sampled.
            if (numSamples != VK_SAMPLE_COUNT_1_BIT)
            {
                params.options |= TEST_OPTION_CLOSELY_PACKED_BIT;
                addInstanceTestCaseWithPrograms<Test>(group,
                                                      (getString(numSamples) + "_packed" + options.testSuffix).c_str(),
                                                      supportCheck, initPrograms, params);
            }
        }
    }
}

} // namespace VerifySamples

// Draw tests with at least two "passes" where sample locations may change.
// Test case is based on a combination of parameters defined below. Not all combinations are compatible.
namespace Draw
{

//! Options common to all test cases
enum TestOptionFlagBits
{
    // clang-format off
    TEST_OPTION_SAME_PATTERN_BIT             = (1 << 0), //!< Use the same sample pattern for all operations
    TEST_OPTION_DYNAMIC_STATE_BIT            = (1 << 1), //!< Use dynamic pipeline state to pass in sample locations
    TEST_OPTION_SECONDARY_COMMAND_BUFFER_BIT = (1 << 2), //!< Put drawing commands in a secondary buffer, including sample locations change (if dynamic)
    TEST_OPTION_GENERAL_LAYOUT_BIT           = (1 << 3), //!< Transition the image to general layout at some point in rendering
    TEST_OPTION_WAIT_EVENTS_BIT              = (1 << 4), //!< Use image memory barriers with vkCmdWaitEvents rather than vkCmdPipelineBarrier
    TEST_OPTION_FRAGMENT_SHADING_RATE_BIT    = (1 << 5), //!< Use VK_KHR_fragment_shading_rate
    TEST_OPTION_STD_SAMPLE_LOCATIONS_BIT     = (1 << 6), //!< Use std locations. Incompatible with dynamic state, requires same pattern.
    // clang-format on
};
typedef uint32_t TestOptionFlags;

//! Determines where draws/clears with custom samples occur in the test
enum TestDrawIn
{
    TEST_DRAW_IN_RENDER_PASSES = 0u, //!< Each operation in a separate render pass
    TEST_DRAW_IN_SUBPASSES,          //!< Each operation in a separate subpass of the same render pass
    TEST_DRAW_IN_SAME_SUBPASS,       //!< Each operation in the same subpass
};

//! How a clear before the second pass will be done
enum TestClears
{
    TEST_CLEARS_NO_CLEAR = 0u,         //!< Don't clear
    TEST_CLEARS_LOAD_OP_CLEAR,         //!< Render pass attachment load clear
    TEST_CLEARS_CMD_CLEAR_ATTACHMENTS, //!< vkCmdClearAttachments within a subpass
    TEST_CLEARS_CMD_CLEAR_IMAGE,       //!< vkCmdClear{Color|DepthStencil}Image outside a render pass
};

//! What type of image will be verified with custom samples
enum TestImageAspect
{
    TEST_IMAGE_ASPECT_COLOR = 0u, //!< Color image
    TEST_IMAGE_ASPECT_DEPTH,      //!< Depth aspect of an image (can be mixed format)
    TEST_IMAGE_ASPECT_STENCIL,    //!< Stencil aspect of an image (can be mixed format)
};

struct TestParams
{
    PipelineConstructionType pipelineConstructionType;
    VkSampleCountFlagBits numSamples;
    TestOptionFlags options;
    TestDrawIn drawIn;
    TestClears clears;
    TestImageAspect imageAspect;
};

void checkSupportDrawTests(Context &context, const TestParams params)
{
    const bool useStdLocations = (params.options & TEST_OPTION_STD_SAMPLE_LOCATIONS_BIT);
    checkSupportSampleLocations(context, useStdLocations);

    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SAMPLE_RATE_SHADING);

    if ((context.getDeviceProperties().limits.framebufferColorSampleCounts & params.numSamples) == 0u)
        TCU_THROW(NotSupportedError, "framebufferColorSampleCounts: sample count not supported");

    if (!useStdLocations &&
        (getSampleLocationsPropertiesEXT(context).sampleLocationSampleCounts & params.numSamples) == 0u)
        TCU_THROW(NotSupportedError, "VkPhysicalDeviceSampleLocationsPropertiesEXT: sample count not supported");

    // Are we allowed to modify the sample pattern within the same subpass?
    if (params.drawIn == TEST_DRAW_IN_SAME_SUBPASS && ((params.options & TEST_OPTION_SAME_PATTERN_BIT) == 0) &&
        !getSampleLocationsPropertiesEXT(context).variableSampleLocations)
        TCU_THROW(NotSupportedError,
                  "VkPhysicalDeviceSampleLocationsPropertiesEXT: variableSampleLocations not supported");

    if (TEST_OPTION_FRAGMENT_SHADING_RATE_BIT & params.options)
        checkFragmentShadingRateRequirements(context, params.numSamples);

    checkPipelineConstructionRequirements(context.getInstanceInterface(), context.getPhysicalDevice(),
                                          params.pipelineConstructionType);
}

const char *getString(const TestImageAspect aspect)
{
    switch (aspect)
    {
    case TEST_IMAGE_ASPECT_COLOR:
        return "color";
    case TEST_IMAGE_ASPECT_DEPTH:
        return "depth";
    case TEST_IMAGE_ASPECT_STENCIL:
        return "stencil";
    }
    DE_ASSERT(0);
    return nullptr;
}

const char *getString(const TestDrawIn drawIn)
{
    switch (drawIn)
    {
    case TEST_DRAW_IN_RENDER_PASSES:
        return "separate_renderpass";
    case TEST_DRAW_IN_SUBPASSES:
        return "separate_subpass";
    case TEST_DRAW_IN_SAME_SUBPASS:
        return "same_subpass";
    }
    DE_ASSERT(0);
    return nullptr;
}

const char *getString(const TestClears clears)
{
    switch (clears)
    {
    case TEST_CLEARS_NO_CLEAR:
        return "no_clear";
    case TEST_CLEARS_LOAD_OP_CLEAR:
        return "load_op_clear";
    case TEST_CLEARS_CMD_CLEAR_ATTACHMENTS:
        return "clear_attachments";
    case TEST_CLEARS_CMD_CLEAR_IMAGE:
        return "clear_image";
    }
    DE_ASSERT(0);
    return nullptr;
}

std::string getTestOptionFlagsString(const uint32_t flags)
{
    std::ostringstream str;

    if ((flags & TEST_OPTION_SAME_PATTERN_BIT) != 0)
        str << (str.tellp() > 0 ? "_" : "") << "same_pattern";
    if ((flags & TEST_OPTION_DYNAMIC_STATE_BIT) != 0)
        str << (str.tellp() > 0 ? "_" : "") << "dynamic";
    if ((flags & TEST_OPTION_SECONDARY_COMMAND_BUFFER_BIT) != 0)
        str << (str.tellp() > 0 ? "_" : "") << "secondary_cmd_buf";
    if ((flags & TEST_OPTION_GENERAL_LAYOUT_BIT) != 0)
        str << (str.tellp() > 0 ? "_" : "") << "general_layout";
    if ((flags & TEST_OPTION_WAIT_EVENTS_BIT) != 0)
        str << (str.tellp() > 0 ? "_" : "") << "event";

    return str.str();
}

void initPrograms(SourceCollections &programCollection, const TestParams)
{
    // Vertex shader
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) in  vec4 in_position;\n"
            << "layout(location = 1) in  vec4 in_color;\n"
            << "layout(location = 0) out vec4 o_color;\n"
            << "\n"
            << "out gl_PerVertex {\n"
            << "    vec4 gl_Position;\n"
            << "};\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    gl_Position = in_position;\n"
            << "    o_color     = in_color;\n"
            << "\n"
            // We use instance index to draw the left shape (index = 0) or the right shape (index = 1).
            // Vertices are squished and moved to either half of the viewport.
            << "    if (gl_InstanceIndex == 0)\n"
            << "        gl_Position.x = 0.5 * (gl_Position.x - 1.0);\n"
            << "    else if (gl_InstanceIndex == 1)\n"
            << "        gl_Position.x = 0.5 * (gl_Position.x + 1.0);\n"
            << "}\n";

        programCollection.glslSources.add("vert") << glu::VertexSource(src.str());
    }

    // Fragment shader
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) in  vec4 in_color;\n"
            << "layout(location = 0) out vec4 o_color;\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    o_color = in_color;\n"
            << "}\n";

        programCollection.glslSources.add("frag") << glu::FragmentSource(src.str());
    }
}

//! Draw shapes using changing sample patterns. Add clears and other operations as necessary
class DrawTest : public TestInstance
{
    static const uint32_t NUM_PASSES = 2u;

public:
    DrawTest(Context &context, const TestParams params)
        : TestInstance(context)
        , m_params(params)
        , m_sampleLocationsProperties(useStdLocations() ? initVulkanStructure() :
                                                          getSampleLocationsPropertiesEXT(context))
        , m_renderSize(64, 32)
        , m_numVertices(0)
        , m_colorFormat(VK_FORMAT_R8G8B8A8_UNORM)
        , m_depthStencilFormat(VK_FORMAT_UNDEFINED)
        , m_depthStencilAspect(0)
    {
        if (useStdLocations())
        {
            m_gridSize = UVec2(1u, 1u);
        }
        else
        {
            VkMultisamplePropertiesEXT multisampleProperties = {
                VK_STRUCTURE_TYPE_MULTISAMPLE_PROPERTIES_EXT, // VkStructureType    sType;
                nullptr,                                      // void*              pNext;
                VkExtent2D(),                                 // VkExtent2D         maxSampleLocationGridSize;
            };

            // For this test always use the full pixel grid
            m_context.getInstanceInterface().getPhysicalDeviceMultisamplePropertiesEXT(
                m_context.getPhysicalDevice(), m_params.numSamples, &multisampleProperties);
            m_gridSize.x() = multisampleProperties.maxSampleLocationGridSize.width;
            m_gridSize.y() = multisampleProperties.maxSampleLocationGridSize.height;
        }
    }

    tcu::TestStatus iterate(void)
    {
        // Requirements
        if (!(m_gridSize.x() >= 1 && m_gridSize.y() >= 1))
            TCU_FAIL("maxSampleLocationGridSize is invalid");

        // Images
        {
            const DeviceInterface &vk = m_context.getDeviceInterface();
            const VkDevice device     = m_context.getDevice();
            Allocator &allocator      = m_context.getDefaultAllocator();
            const VkImageUsageFlags colorImageUsageFlags =
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

            m_colorImage      = makeImage(vk, device, (VkImageCreateFlags)0, m_colorFormat, m_renderSize,
                                          m_params.numSamples, colorImageUsageFlags);
            m_colorImageAlloc = bindImage(vk, device, allocator, *m_colorImage, MemoryRequirement::Any);
            m_colorImageView  = makeImageView(vk, device, *m_colorImage, VK_IMAGE_VIEW_TYPE_2D, m_colorFormat,
                                              makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u));

            m_resolveImage      = makeImage(vk, device, (VkImageCreateFlags)0, m_colorFormat, m_renderSize,
                                            VK_SAMPLE_COUNT_1_BIT, colorImageUsageFlags);
            m_resolveImageAlloc = bindImage(vk, device, allocator, *m_resolveImage, MemoryRequirement::Any);
            m_resolveImageView  = makeImageView(vk, device, *m_resolveImage, VK_IMAGE_VIEW_TYPE_2D, m_colorFormat,
                                                makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u));

            const VkDeviceSize colorBufferSize =
                m_renderSize.x() * m_renderSize.y() * tcu::getPixelSize(mapVkFormat(m_colorFormat));
            m_colorBuffer      = makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            m_colorBufferAlloc = bindBuffer(vk, device, allocator, *m_colorBuffer, MemoryRequirement::HostVisible);

            if (m_params.imageAspect != TEST_IMAGE_ASPECT_COLOR)
            {
                const VkImageUsageFlags depthStencilImageUsageFlags =
                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                const auto createFlags =
                    (useStdLocations() ? 0 : VK_IMAGE_CREATE_SAMPLE_LOCATIONS_COMPATIBLE_DEPTH_BIT_EXT);

                m_depthStencilFormat = findSupportedDepthStencilFormat(m_context, useDepth(), useStencil());
                m_depthStencilAspect = (useDepth() ? VK_IMAGE_ASPECT_DEPTH_BIT : (VkImageAspectFlagBits)0) |
                                       (useStencil() ? VK_IMAGE_ASPECT_STENCIL_BIT : (VkImageAspectFlagBits)0);
                m_depthStencilImage = makeImage(vk, device, createFlags, m_depthStencilFormat, m_renderSize,
                                                m_params.numSamples, depthStencilImageUsageFlags);
                m_depthStencilImageAlloc =
                    bindImage(vk, device, allocator, *m_depthStencilImage, MemoryRequirement::Any);
                m_depthStencilImageView =
                    makeImageView(vk, device, *m_depthStencilImage, VK_IMAGE_VIEW_TYPE_2D, m_depthStencilFormat,
                                  makeImageSubresourceRange(m_depthStencilAspect, 0u, 1u, 0u, 1u));
            }
        }

        // Vertices
        {
            const DeviceInterface &vk = m_context.getDeviceInterface();
            const VkDevice device     = m_context.getDevice();
            Allocator &allocator      = m_context.getDefaultAllocator();

            std::vector<PositionColor> vertices;

            if (useDepth())
            {
                append(vertices, genVerticesShapes(RGBA::black().toVec(),
                                                   DEPTH_REFERENCE / 2.0f)); // mask above (z = 0.0 is nearest)
                append(vertices, genVerticesFullQuad(RGBA::white().toVec(),
                                                     DEPTH_REFERENCE)); // fill below the mask, using the depth test
            }
            else if (useStencil())
            {
                append(vertices, genVerticesShapes(RGBA::black().toVec(), DEPTH_REFERENCE)); // first mask
                append(vertices,
                       genVerticesFullQuad(RGBA::white().toVec(),
                                           DEPTH_REFERENCE / 2.0f)); // then fill the whole area, using the stencil test
            }
            else
                vertices = genVerticesShapes();

            const VkDeviceSize vertexBufferSize = static_cast<VkDeviceSize>(vertices.size() * sizeof(vertices[0]));

            m_numVertices       = static_cast<uint32_t>(vertices.size());
            m_vertexBuffer      = makeBuffer(vk, device, vertexBufferSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
            m_vertexBufferAlloc = bindBuffer(vk, device, allocator, *m_vertexBuffer, MemoryRequirement::HostVisible);

            std::memcpy(m_vertexBufferAlloc->getHostPtr(), dataOrNullPtr(vertices),
                        static_cast<std::size_t>(vertexBufferSize));
            flushAlloc(vk, device, *m_vertexBufferAlloc);
        }

        // Multisample pixel grids - set up two sample patterns for two draw passes
        {
            const uint32_t numGrids = (useSameSamplePattern() ? 1u : NUM_PASSES);
            m_pixelGrids.reserve(numGrids);

            if (!useSameSamplePattern())
                DE_ASSERT(!useStdLocations());

            for (uint32_t passNdx = 0u; passNdx < numGrids; ++passNdx)
            {
                m_pixelGrids.push_back(MultisamplePixelGrid(m_gridSize, m_params.numSamples));

                if (useStdLocations())
                    fillSampleLocationsStd(m_pixelGrids.back());
                else
                {
                    const uint32_t seed = 142u + 75u * passNdx;
                    fillSampleLocationsRandom(m_pixelGrids.back(),
                                              m_sampleLocationsProperties.sampleLocationSubPixelBits, seed);
                }

                logPixelGrid(m_context.getTestContext().getLog(), m_sampleLocationsProperties, m_pixelGrids.back());
            }
        }

        // Some test cases will not clear the left hand image, so we can use it directly
        const bool isClearCase      = (m_params.clears != TEST_CLEARS_NO_CLEAR);
        const bool hasLeftSideImage = (!isClearCase || (m_params.drawIn != TEST_DRAW_IN_RENDER_PASSES &&
                                                        m_params.clears != TEST_CLEARS_CMD_CLEAR_ATTACHMENTS));

        // Render second pass reference image with the first pattern
        tcu::TextureLevel refImagePattern0;
        if (!useSameSamplePattern() && !hasLeftSideImage)
        {
            const tcu::TextureFormat colorFormat = mapVkFormat(m_colorFormat);

            drawPatternChangeReference();

            refImagePattern0.setStorage(colorFormat, m_renderSize.x(), m_renderSize.y());
            tcu::copy(refImagePattern0.getAccess(),
                      tcu::ConstPixelBufferAccess(colorFormat, tcu::IVec3(m_renderSize.x(), m_renderSize.y(), 1),
                                                  m_colorBufferAlloc->getHostPtr()));
        }

        // Two-pass rendering

        switch (m_params.drawIn)
        {
        case TEST_DRAW_IN_RENDER_PASSES:
            drawRenderPasses();
            break;
        case TEST_DRAW_IN_SUBPASSES:
            drawSubpasses();
            break;
        case TEST_DRAW_IN_SAME_SUBPASS:
            drawSameSubpass();
            break;

        default:
            DE_ASSERT(0);
            break;
        }

        // Log the result

        const tcu::ConstPixelBufferAccess image(
            tcu::ConstPixelBufferAccess(mapVkFormat(m_colorFormat), tcu::IVec3(m_renderSize.x(), m_renderSize.y(), 1),
                                        m_colorBufferAlloc->getHostPtr()));

        m_context.getTestContext().getLog()
            << tcu::TestLog::ImageSet("Result", "Final result") << tcu::TestLog::Image("resolve0", "resolve0", image)
            << tcu::TestLog::EndImageSet;

        // Verify result
        {
            DE_ASSERT((m_renderSize.x() % 2) == 0);
            DE_ASSERT((m_renderSize.y() % 2) == 0);

            // Count colors in each image half separately, each half may have its own background color
            const int numBackgroundColors    = 1;
            const int numExpectedColorsRight = numBackgroundColors + static_cast<int>(m_params.numSamples);
            const int numExpectedColorsLeft  = (isClearCase ? numBackgroundColors : numExpectedColorsRight);
            const int numActualColorsLeft =
                countUniqueColors(tcu::getSubregion(image, 0, 0, m_renderSize.x() / 2, m_renderSize.y()));
            const int numActualColorsRight = countUniqueColors(
                tcu::getSubregion(image, m_renderSize.x() / 2, 0, m_renderSize.x() / 2, m_renderSize.y()));

            if (numActualColorsLeft != numExpectedColorsLeft || numActualColorsRight != numExpectedColorsRight)
            {
                std::ostringstream msg;
                msg << "Unique colors in each side of the image (left, right): Expected (" << numExpectedColorsLeft
                    << ", " << numExpectedColorsRight << ") and got (" << numActualColorsLeft << ", "
                    << numActualColorsRight << ")";

                m_context.getTestContext().getLog() << tcu::TestLog::Message << msg.str() << tcu::TestLog::EndMessage;

                TCU_FAIL("Resolved image has incorrect unique color counts; check log for details --");
            }

            if (hasLeftSideImage)
            {
                // Compare the left and the right half
                const bool match = intThresholdCompare(
                    tcu::getSubregion(image, 0, 0, m_renderSize.x() / 2, m_renderSize.y()),
                    tcu::getSubregion(image, m_renderSize.x() / 2, 0, m_renderSize.x() / 2, m_renderSize.y()),
                    UVec4(2u));
                if (useSameSamplePattern() && !match)
                    TCU_FAIL("Multisample pattern should be identical in both image halves");
                else if (!useSameSamplePattern() && match)
                    TCU_FAIL("Multisample pattern doesn't seem to change between left and right image halves");
            }
            else if (!useSameSamplePattern())
            {
                // Compare the right half with the previously rendered reference image -- patterns should be different
                bool match = intThresholdCompare(
                    tcu::getSubregion(refImagePattern0.getAccess(), m_renderSize.x() / 2, 0, m_renderSize.x() / 2,
                                      m_renderSize.y()),
                    tcu::getSubregion(image, m_renderSize.x() / 2, 0, m_renderSize.x() / 2, m_renderSize.y()),
                    UVec4(2u));
                if (match)
                    TCU_FAIL("Multisample pattern doesn't seem to change between passes");
            }
        }

        return tcu::TestStatus::pass("Pass");
    }

protected:
    bool useDepth(void) const
    {
        return m_params.imageAspect == TEST_IMAGE_ASPECT_DEPTH;
    }
    bool useStencil(void) const
    {
        return m_params.imageAspect == TEST_IMAGE_ASPECT_STENCIL;
    }
    bool useSameSamplePattern(void) const
    {
        return (m_params.options & TEST_OPTION_SAME_PATTERN_BIT) != 0u;
    }
    bool useDynamicState(void) const
    {
        return (m_params.options & TEST_OPTION_DYNAMIC_STATE_BIT) != 0u;
    }
    bool useSecondaryCmdBuffer(void) const
    {
        return (m_params.options & TEST_OPTION_SECONDARY_COMMAND_BUFFER_BIT) != 0u;
    }
    bool useGeneralLayout(void) const
    {
        return (m_params.options & TEST_OPTION_GENERAL_LAYOUT_BIT) != 0u;
    }
    bool useWaitEvents(void) const
    {
        return (m_params.options & TEST_OPTION_WAIT_EVENTS_BIT) != 0u;
    }
    bool useFragmentShadingRate(void) const
    {
        return (m_params.options & TEST_OPTION_FRAGMENT_SHADING_RATE_BIT) != 0u;
    }

    bool useStdLocations(void) const
    {
        return (m_params.options & TEST_OPTION_STD_SAMPLE_LOCATIONS_BIT) != 0u;
    }

    bool isMSAA(void) const
    {
        return (m_params.numSamples != VK_SAMPLE_COUNT_1_BIT);
    }

    //! Draw the second pass image, but with sample pattern from the first pass -- used to verify that the pattern is different
    void drawPatternChangeReference(void)
    {
        const InstanceInterface &vki          = m_context.getInstanceInterface();
        const DeviceInterface &vk             = m_context.getDeviceInterface();
        const VkPhysicalDevice physicalDevice = m_context.getPhysicalDevice();
        const VkDevice device                 = m_context.getDevice();
        const VkViewport viewport             = makeViewport(m_renderSize);
        const VkRect2D renderArea             = makeRect2D(m_renderSize);
        const VkRect2D scissor                = makeRect2D(m_renderSize);
        const ShaderWrapper vertexModule(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("vert"), 0u));
        const ShaderWrapper fragmentModule(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("frag"), 0u));
        const PipelineLayoutWrapper pipelineLayout(m_params.pipelineConstructionType, vk, device);
        const VkSampleLocationsInfoEXT sampleLocationsInfo = makeSampleLocationsInfo(m_pixelGrids[0]);
        const VkClearValue clearColor0 = (m_params.clears == TEST_CLEARS_NO_CLEAR ? makeClearValueColor(CLEAR_COLOR_0) :
                                                                                    makeClearValueColor(CLEAR_COLOR_1));

        RenderTarget rt;

        rt.addAttachment(*m_colorImage,                            // VkImage                      image
                         *m_colorImageView,                        // VkImageView                  imageView,
                         (VkAttachmentDescriptionFlags)0,          // VkAttachmentDescriptionFlags flags,
                         m_colorFormat,                            // VkFormat                     format,
                         m_params.numSamples,                      // VkSampleCountFlagBits        numSamples,
                         VK_ATTACHMENT_LOAD_OP_CLEAR,              // VkAttachmentLoadOp           loadOp,
                         VK_ATTACHMENT_STORE_OP_STORE,             // VkAttachmentStoreOp          storeOp,
                         VK_ATTACHMENT_LOAD_OP_DONT_CARE,          // VkAttachmentLoadOp           stencilLoadOp,
                         VK_ATTACHMENT_STORE_OP_DONT_CARE,         // VkAttachmentStoreOp          stencilStoreOp,
                         VK_IMAGE_LAYOUT_UNDEFINED,                // VkImageLayout                initialLayout,
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout                finalLayout,
                         clearColor0);                             // VkClearValue                 clearValue,

        rt.addAttachment(*m_resolveImage,                          // VkImage                      image
                         *m_resolveImageView,                      // VkImageView                  imageView,
                         (VkAttachmentDescriptionFlags)0,          // VkAttachmentDescriptionFlags flags,
                         m_colorFormat,                            // VkFormat                     format,
                         VK_SAMPLE_COUNT_1_BIT,                    // VkSampleCountFlagBits        numSamples,
                         VK_ATTACHMENT_LOAD_OP_DONT_CARE,          // VkAttachmentLoadOp           loadOp,
                         VK_ATTACHMENT_STORE_OP_STORE,             // VkAttachmentStoreOp          storeOp,
                         VK_ATTACHMENT_LOAD_OP_DONT_CARE,          // VkAttachmentLoadOp           stencilLoadOp,
                         VK_ATTACHMENT_STORE_OP_DONT_CARE,         // VkAttachmentStoreOp          stencilStoreOp,
                         VK_IMAGE_LAYOUT_UNDEFINED,                // VkImageLayout                initialLayout,
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout                finalLayout,
                         VkClearValue());                          // VkClearValue                 clearValue,

        if (isMSAA())
        {
            rt.addSubpassColorAttachmentWithResolve(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 1u,
                                                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        }
        else
        {
            rt.addSubpassColorAttachment(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        }

        if (useDepth() || useStencil())
        {
            const auto sampleLocationsPtr = (useStdLocations() ? nullptr : &sampleLocationsInfo);

            rt.addAttachment(
                *m_depthStencilImage,                             // VkImage                        image
                *m_depthStencilImageView,                         // VkImageView                    imageView,
                (VkAttachmentDescriptionFlags)0,                  // VkAttachmentDescriptionFlags    flags,
                m_depthStencilFormat,                             // VkFormat                        format,
                m_params.numSamples,                              // VkSampleCountFlagBits        numSamples,
                VK_ATTACHMENT_LOAD_OP_CLEAR,                      // VkAttachmentLoadOp            loadOp,
                VK_ATTACHMENT_STORE_OP_STORE,                     // VkAttachmentStoreOp            storeOp,
                VK_ATTACHMENT_LOAD_OP_CLEAR,                      // VkAttachmentLoadOp            stencilLoadOp,
                VK_ATTACHMENT_STORE_OP_STORE,                     // VkAttachmentStoreOp            stencilStoreOp,
                VK_IMAGE_LAYOUT_UNDEFINED,                        // VkImageLayout                initialLayout,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, // VkImageLayout                finalLayout,
                makeClearValueDepthStencil(DEPTH_CLEAR,
                                           STENCIL_REFERENCE), // VkClearValue                    clearValue,
                sampleLocationsPtr);                           // VkSampleLocationsInfoEXT*    pInitialSampleLocations

            rt.addSubpassDepthStencilAttachment(2u, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                                sampleLocationsPtr);
        }

        rt.bake(vk, device, m_params.pipelineConstructionType, m_renderSize);

        GraphicsPipelineWrapper pipeline(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                         m_params.pipelineConstructionType);
        preparePipelineWrapper(
            pipeline, std::vector<VkDynamicState>(), pipelineLayout, rt.getRenderPass(), vertexModule, fragmentModule,
            /*subpass index*/ 0u, viewport, scissor, m_params.numSamples, /*use sample locations*/ true,
            sampleLocationsInfo, useDepth(), useStencil(), VERTEX_INPUT_VEC4_VEC4, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
            stencilOpStateDrawOnce(), useFragmentShadingRate(), useStdLocations());

        const Unique<VkCommandPool> cmdPool(createCommandPool(
            vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, m_context.getUniversalQueueFamilyIndex()));
        const Unique<VkCommandBuffer> cmdBuffer(makeCommandBuffer(vk, device, *cmdPool));
        Move<VkCommandBuffer> secondaryCmdBuffer;
        VkCommandBuffer currentCmdBuffer = *cmdBuffer;

        beginCommandBuffer(vk, currentCmdBuffer);
        rt.recordBeginRenderPass(
            vk, currentCmdBuffer, renderArea,
            (useSecondaryCmdBuffer() ? VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS : VK_SUBPASS_CONTENTS_INLINE),
            useStdLocations());

        // For maximum consistency also use a secondary command buffer, if the two-pass path uses it
        if (useSecondaryCmdBuffer())
        {
            secondaryCmdBuffer = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);
            currentCmdBuffer   = *secondaryCmdBuffer;

            beginSecondaryCommandBuffer(vk, currentCmdBuffer, rt.getRenderPassWrapper(), /*subpass*/ 0u,
                                        m_params.numSamples, m_params.pipelineConstructionType);
        }

        vk.cmdBindVertexBuffers(currentCmdBuffer, /*first binding*/ 0u, /*num bindings*/ 1u, &m_vertexBuffer.get(),
                                /*offsets*/ &ZERO);
        pipeline.bind(currentCmdBuffer);

        // Draw the right shape only
        vk.cmdDraw(currentCmdBuffer, m_numVertices, /*instance count*/ 1u, /*first vertex*/ 0u, /*first instance*/ 1u);

        if (useSecondaryCmdBuffer())
        {
            endCommandBuffer(vk, currentCmdBuffer);
            currentCmdBuffer = *cmdBuffer;

            vk.cmdExecuteCommands(currentCmdBuffer, 1u, &secondaryCmdBuffer.get());
        }

        rt.endRenderPass(vk, *cmdBuffer);

        // Color/Resolve image -> host buffer
        {
            const VkImage sourceImage = (isMSAA() ? *m_resolveImage : *m_colorImage);

            recordCopyImageToBuffer(vk, *cmdBuffer, m_renderSize, sourceImage, *m_colorBuffer);
        }

        endCommandBuffer(vk, *cmdBuffer);
        submitCommandsAndWait(vk, device, m_context.getUniversalQueue(), *cmdBuffer);

        invalidateAlloc(vk, device, *m_colorBufferAlloc);
    }

    //! Draw two shapes with distinct sample patterns, each in its own render pass
    void drawRenderPasses(void)
    {
        const InstanceInterface &vki          = m_context.getInstanceInterface();
        const DeviceInterface &vk             = m_context.getDeviceInterface();
        const VkPhysicalDevice physicalDevice = m_context.getPhysicalDevice();
        const VkDevice device                 = m_context.getDevice();
        const VkViewport viewport             = makeViewport(m_renderSize);
        const VkRect2D renderArea             = makeRect2D(m_renderSize);
        const VkRect2D scissor                = makeRect2D(m_renderSize);
        const ShaderWrapper vertexModule(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("vert"), 0u));
        const ShaderWrapper fragmentModule(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("frag"), 0u));
        const PipelineLayoutWrapper pipelineLayout(m_params.pipelineConstructionType, vk, device);
        const VkClearValue clearColor0        = makeClearValueColor(CLEAR_COLOR_0);
        const VkClearValue clearColor1        = makeClearValueColor(CLEAR_COLOR_1);
        const VkClearValue clearDepthStencil0 = makeClearValueDepthStencil(DEPTH_CLEAR, STENCIL_REFERENCE);
        const VkSampleLocationsInfoEXT sampleLocationsInfo[NUM_PASSES] = {
            makeSampleLocationsInfo(m_pixelGrids[0]),
            makeSampleLocationsInfo(m_pixelGrids[useSameSamplePattern() ? 0 : 1]),
        };
        const Unique<VkCommandPool> cmdPool(createCommandPool(
            vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, m_context.getUniversalQueueFamilyIndex()));
        Move<VkCommandBuffer> cmdBuffer[NUM_PASSES] = {
            makeCommandBuffer(vk, device, *cmdPool),
            makeCommandBuffer(vk, device, *cmdPool),
        };
        Move<VkCommandBuffer> secondaryCmdBuffer[NUM_PASSES];
        RenderTarget rt[NUM_PASSES];
        std::vector<GraphicsPipelineWrapper> pipelines;
        Move<VkEvent> event[2]; /*color and depth/stencil*/

        // Layouts expected by the second render pass
        const VkImageLayout colorLayout1        = useGeneralLayout() && !(useDepth() || useStencil()) ?
                                                      VK_IMAGE_LAYOUT_GENERAL :
                                                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        const VkImageLayout depthStencilLayout1 = useGeneralLayout() && (useDepth() || useStencil()) ?
                                                      VK_IMAGE_LAYOUT_GENERAL :
                                                      VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        // First render pass - no resolves
        {
            rt[0].addAttachment(*m_colorImage,                    // VkImage                      image
                                *m_colorImageView,                // VkImageView                  imageView,
                                (VkAttachmentDescriptionFlags)0,  // VkAttachmentDescriptionFlags flags,
                                m_colorFormat,                    // VkFormat                     format,
                                m_params.numSamples,              // VkSampleCountFlagBits        numSamples,
                                VK_ATTACHMENT_LOAD_OP_CLEAR,      // VkAttachmentLoadOp           loadOp,
                                VK_ATTACHMENT_STORE_OP_STORE,     // VkAttachmentStoreOp          storeOp,
                                VK_ATTACHMENT_LOAD_OP_DONT_CARE,  // VkAttachmentLoadOp           stencilLoadOp,
                                VK_ATTACHMENT_STORE_OP_DONT_CARE, // VkAttachmentStoreOp          stencilStoreOp,
                                VK_IMAGE_LAYOUT_UNDEFINED,        // VkImageLayout                initialLayout,
                                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout        finalLayout,
                                clearColor0);                             // VkClearValue         clearValue,

            rt[0].addSubpassColorAttachment(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

            if (useDepth() || useStencil())
            {
                const auto pInitialSampleLocations = (useStdLocations() ? nullptr : &sampleLocationsInfo[0]);

                rt[0].addAttachment(
                    *m_depthStencilImage,                             // VkImage                      image
                    *m_depthStencilImageView,                         // VkImageView                  imageView,
                    (VkAttachmentDescriptionFlags)0,                  // VkAttachmentDescriptionFlags flags,
                    m_depthStencilFormat,                             // VkFormat                     format,
                    m_params.numSamples,                              // VkSampleCountFlagBits        numSamples,
                    VK_ATTACHMENT_LOAD_OP_CLEAR,                      // VkAttachmentLoadOp           loadOp,
                    VK_ATTACHMENT_STORE_OP_STORE,                     // VkAttachmentStoreOp          storeOp,
                    VK_ATTACHMENT_LOAD_OP_CLEAR,                      // VkAttachmentLoadOp           stencilLoadOp,
                    VK_ATTACHMENT_STORE_OP_STORE,                     // VkAttachmentStoreOp          stencilStoreOp,
                    VK_IMAGE_LAYOUT_UNDEFINED,                        // VkImageLayout                initialLayout,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, // VkImageLayout                finalLayout,
                    clearDepthStencil0,                               // VkClearValue                 clearValue,
                    pInitialSampleLocations); // VkSampleLocationsInfoEXT*    pInitialSampleLocations

                rt[0].addSubpassDepthStencilAttachment(1u, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                                       pInitialSampleLocations);
            }

            rt[0].bake(vk, device, m_params.pipelineConstructionType, m_renderSize);
        }

        // Second render pass
        {
            const VkAttachmentLoadOp loadOp =
                (m_params.clears == TEST_CLEARS_LOAD_OP_CLEAR ? VK_ATTACHMENT_LOAD_OP_CLEAR :
                                                                VK_ATTACHMENT_LOAD_OP_LOAD);

            rt[1].addAttachment(*m_colorImage,                    // VkImage                        image
                                *m_colorImageView,                // VkImageView                    imageView,
                                (VkAttachmentDescriptionFlags)0,  // VkAttachmentDescriptionFlags    flags,
                                m_colorFormat,                    // VkFormat                        format,
                                m_params.numSamples,              // VkSampleCountFlagBits        numSamples,
                                loadOp,                           // VkAttachmentLoadOp            loadOp,
                                VK_ATTACHMENT_STORE_OP_STORE,     // VkAttachmentStoreOp            storeOp,
                                VK_ATTACHMENT_LOAD_OP_DONT_CARE,  // VkAttachmentLoadOp            stencilLoadOp,
                                VK_ATTACHMENT_STORE_OP_DONT_CARE, // VkAttachmentStoreOp            stencilStoreOp,
                                colorLayout1,                     // VkImageLayout                initialLayout,
                                colorLayout1,                     // VkImageLayout                finalLayout,
                                clearColor1);                     // VkClearValue                    clearValue,

            rt[1].addAttachment(*m_resolveImage,                  // VkImage                        image
                                *m_resolveImageView,              // VkImageView                    imageView,
                                (VkAttachmentDescriptionFlags)0,  // VkAttachmentDescriptionFlags    flags,
                                m_colorFormat,                    // VkFormat                        format,
                                VK_SAMPLE_COUNT_1_BIT,            // VkSampleCountFlagBits        numSamples,
                                VK_ATTACHMENT_LOAD_OP_DONT_CARE,  // VkAttachmentLoadOp            loadOp,
                                VK_ATTACHMENT_STORE_OP_STORE,     // VkAttachmentStoreOp            storeOp,
                                VK_ATTACHMENT_LOAD_OP_DONT_CARE,  // VkAttachmentLoadOp            stencilLoadOp,
                                VK_ATTACHMENT_STORE_OP_DONT_CARE, // VkAttachmentStoreOp            stencilStoreOp,
                                VK_IMAGE_LAYOUT_UNDEFINED,        // VkImageLayout                initialLayout,
                                colorLayout1,                     // VkImageLayout                finalLayout,
                                VkClearValue());                  // VkClearValue                    clearValue,

            if (isMSAA())
            {
                rt[1].addSubpassColorAttachmentWithResolve(0u, colorLayout1, 1u, colorLayout1);
            }
            else
            {
                rt[1].addSubpassColorAttachment(0u, colorLayout1);
            }

            if (useDepth() || useStencil())
            {
                const auto pInitialSampleLocations = (useStdLocations() ? nullptr : &sampleLocationsInfo[1]);

                rt[1].addAttachment(*m_depthStencilImage,            // VkImage                        image
                                    *m_depthStencilImageView,        // VkImageView                    imageView,
                                    (VkAttachmentDescriptionFlags)0, // VkAttachmentDescriptionFlags    flags,
                                    m_depthStencilFormat,            // VkFormat                        format,
                                    m_params.numSamples,             // VkSampleCountFlagBits        numSamples,
                                    loadOp,                          // VkAttachmentLoadOp            loadOp,
                                    VK_ATTACHMENT_STORE_OP_STORE,    // VkAttachmentStoreOp            storeOp,
                                    loadOp,                          // VkAttachmentLoadOp            stencilLoadOp,
                                    VK_ATTACHMENT_STORE_OP_STORE,    // VkAttachmentStoreOp            stencilStoreOp,
                                    depthStencilLayout1,             // VkImageLayout                initialLayout,
                                    depthStencilLayout1,             // VkImageLayout                finalLayout,
                                    clearDepthStencil0,              // VkClearValue                    clearValue,
                                    pInitialSampleLocations); // VkSampleLocationsInfoEXT*    pInitialSampleLocations

                rt[1].addSubpassDepthStencilAttachment(2u, depthStencilLayout1, pInitialSampleLocations);
            }

            rt[1].bake(vk, device, m_params.pipelineConstructionType, m_renderSize);
        }

        // Pipelines
        pipelines.reserve(NUM_PASSES);
        if (useDynamicState())
        {
            DE_ASSERT(!useStdLocations());

            std::vector<VkDynamicState> dynamicState;
            dynamicState.push_back(VK_DYNAMIC_STATE_SAMPLE_LOCATIONS_EXT);

            for (uint32_t passNdx = 0; passNdx < NUM_PASSES; ++passNdx)
            {
                pipelines.emplace_back(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                       m_params.pipelineConstructionType);
                preparePipelineWrapper(pipelines.back(), dynamicState, pipelineLayout, rt[passNdx].getRenderPass(),
                                       vertexModule, fragmentModule,
                                       /*subpass index*/ 0u, viewport, scissor, m_params.numSamples,
                                       /*use sample locations*/ true, makeEmptySampleLocationsInfo(), useDepth(),
                                       useStencil(), VERTEX_INPUT_VEC4_VEC4, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                                       stencilOpStateDrawOnce(), useFragmentShadingRate(), useStdLocations());
            }
        }
        else
            for (uint32_t passNdx = 0; passNdx < NUM_PASSES; ++passNdx)
            {
                pipelines.emplace_back(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                       m_params.pipelineConstructionType);
                preparePipelineWrapper(pipelines.back(), std::vector<VkDynamicState>(), pipelineLayout,
                                       rt[passNdx].getRenderPass(), vertexModule, fragmentModule,
                                       /*subpass index*/ 0u, viewport, scissor, m_params.numSamples,
                                       /*use sample locations*/ true, sampleLocationsInfo[passNdx], useDepth(),
                                       useStencil(), VERTEX_INPUT_VEC4_VEC4, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                                       stencilOpStateDrawOnce(), useFragmentShadingRate(), useStdLocations());
            }

        // Record secondary command buffers

        if (useSecondaryCmdBuffer())
        {
            secondaryCmdBuffer[0] = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);
            secondaryCmdBuffer[1] = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);

            // First render pass contents
            beginSecondaryCommandBuffer(vk, *secondaryCmdBuffer[0], rt[0].getRenderPassWrapper(), /*subpass*/ 0u,
                                        m_params.numSamples, m_params.pipelineConstructionType);
            recordFirstPassContents(*secondaryCmdBuffer[0], pipelines[0], sampleLocationsInfo[0]);
            endCommandBuffer(vk, *secondaryCmdBuffer[0]);

            // Second render pass contents
            beginSecondaryCommandBuffer(vk, *secondaryCmdBuffer[1], rt[1].getRenderPassWrapper(), /*subpass*/ 0u,
                                        m_params.numSamples, m_params.pipelineConstructionType);
            recordSecondPassContents(*secondaryCmdBuffer[1], pipelines[1], sampleLocationsInfo[1], clearColor1,
                                     clearDepthStencil0, scissor);
            endCommandBuffer(vk, *secondaryCmdBuffer[1]);
        }

        // Record primary command buffers

        VkCommandBuffer currentCmdBuffer = *cmdBuffer[0];
        beginCommandBuffer(vk, currentCmdBuffer);

        // First render pass
        if (useSecondaryCmdBuffer())
        {
            rt[0].recordBeginRenderPass(vk, currentCmdBuffer, renderArea, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS,
                                        useStdLocations());
            vk.cmdExecuteCommands(currentCmdBuffer, 1u, &secondaryCmdBuffer[0].get());
            rt[0].endRenderPass(vk, currentCmdBuffer);
        }
        else
        {
            rt[0].recordBeginRenderPass(vk, currentCmdBuffer, renderArea, VK_SUBPASS_CONTENTS_INLINE,
                                        useStdLocations());
            recordFirstPassContents(currentCmdBuffer, pipelines[0], sampleLocationsInfo[0]);
            rt[0].endRenderPass(vk, currentCmdBuffer);
        }

        endCommandBuffer(vk, currentCmdBuffer);

        // Record the second primary command buffer
        currentCmdBuffer = *cmdBuffer[1];
        beginCommandBuffer(vk, currentCmdBuffer);

        if (m_params.clears == TEST_CLEARS_CMD_CLEAR_IMAGE)
        {
            {
                const VkImageLayout finalLayout =
                    (useWaitEvents() ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : colorLayout1);

                recordImageBarrier(vk, currentCmdBuffer, *m_colorImage,
                                   VK_IMAGE_ASPECT_COLOR_BIT,                     // VkImageAspectFlags    aspect,
                                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, // VkPipelineStageFlags srcStageMask,
                                   VK_PIPELINE_STAGE_TRANSFER_BIT,                // VkPipelineStageFlags dstStageMask,
                                   VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,          // VkAccessFlags        srcAccessMask,
                                   VK_ACCESS_TRANSFER_WRITE_BIT,                  // VkAccessFlags        dstAccessMask,
                                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,      // VkImageLayout        oldLayout,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);         // VkImageLayout        newLayout)

                const VkImageSubresourceRange subresourceRange =
                    makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
                vk.cmdClearColorImage(currentCmdBuffer, *m_colorImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                      &clearColor1.color, 1u, &subresourceRange);

                recordImageBarrier(vk, currentCmdBuffer, *m_colorImage,
                                   VK_IMAGE_ASPECT_COLOR_BIT,                     // VkImageAspectFlags    aspect,
                                   VK_PIPELINE_STAGE_TRANSFER_BIT,                // VkPipelineStageFlags srcStageMask,
                                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, // VkPipelineStageFlags dstStageMask,
                                   VK_ACCESS_TRANSFER_WRITE_BIT,                  // VkAccessFlags        srcAccessMask,
                                   (VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                    VK_ACCESS_COLOR_ATTACHMENT_READ_BIT), // VkAccessFlags        dstAccessMask,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,  // VkImageLayout        oldLayout,
                                   finalLayout);                          // VkImageLayout        newLayout)
            }

            if (useDepth() || useStencil())
            {
                const VkImageLayout finalLayout =
                    (useWaitEvents() ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : depthStencilLayout1);

                const auto pSampleLocations = (useStdLocations() ? nullptr : &sampleLocationsInfo[0]);

                recordImageBarrier(vk, currentCmdBuffer, *m_depthStencilImage,
                                   getImageAspectFlags(m_depthStencilFormat),    // VkImageAspectFlags    aspect,
                                   VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,    // VkPipelineStageFlags srcStageMask,
                                   VK_PIPELINE_STAGE_TRANSFER_BIT,               // VkPipelineStageFlags dstStageMask,
                                   VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags        srcAccessMask,
                                   VK_ACCESS_TRANSFER_WRITE_BIT,                 // VkAccessFlags        dstAccessMask,
                                   VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, // VkImageLayout        oldLayout,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,             // VkImageLayout        newLayout)
                                   pSampleLocations);                                // VkSampleLocationsInfoEXT

                const VkImageSubresourceRange subresourceRange =
                    makeImageSubresourceRange(m_depthStencilAspect, 0u, 1u, 0u, 1u);
                vk.cmdClearDepthStencilImage(currentCmdBuffer, *m_depthStencilImage,
                                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearDepthStencil0.depthStencil, 1u,
                                             &subresourceRange);

                recordImageBarrier(vk, currentCmdBuffer, *m_depthStencilImage,
                                   getImageAspectFlags(m_depthStencilFormat),  // VkImageAspectFlags    aspect,
                                   VK_PIPELINE_STAGE_TRANSFER_BIT,             // VkPipelineStageFlags srcStageMask,
                                   VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, // VkPipelineStageFlags dstStageMask,
                                   VK_ACCESS_TRANSFER_WRITE_BIT,               // VkAccessFlags        srcAccessMask,
                                   (VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT), // VkAccessFlags        dstAccessMask,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,          // VkImageLayout        oldLayout,
                                   finalLayout,                                   // VkImageLayout        newLayout)
                                   pSampleLocations);                             // VkSampleLocationsInfoEXT
            }
        }
        else if (!useWaitEvents())
        {
            // Barrier between the render passes

            recordImageBarrier(vk, currentCmdBuffer, *m_colorImage,
                               VK_IMAGE_ASPECT_COLOR_BIT,                     // VkImageAspectFlags    aspect,
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, // VkPipelineStageFlags srcStageMask,
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, // VkPipelineStageFlags dstStageMask,
                               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,          // VkAccessFlags        srcAccessMask,
                               (VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT),    // VkAccessFlags        dstAccessMask,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout        oldLayout,
                               colorLayout1);                            // VkImageLayout        newLayout)

            if (useDepth() || useStencil())
            {
                recordImageBarrier(vk, currentCmdBuffer, *m_depthStencilImage,
                                   getImageAspectFlags(m_depthStencilFormat),    // VkImageAspectFlags    aspect,
                                   VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,    // VkPipelineStageFlags srcStageMask,
                                   VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,   // VkPipelineStageFlags dstStageMask,
                                   VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags        srcAccessMask,
                                   (VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT), // VkAccessFlags        dstAccessMask,
                                   VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, // VkImageLayout        oldLayout,
                                   depthStencilLayout1);                             // VkImageLayout        newLayout)
            }
        }

        if (useWaitEvents())
        {
            // Use events to sync both render passes
            event[0] = makeEvent(vk, device);
            vk.cmdSetEvent(currentCmdBuffer, *event[0], VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

            recordWaitEventWithImage(
                vk, currentCmdBuffer, *event[0], *m_colorImage,
                VK_IMAGE_ASPECT_COLOR_BIT,                     // VkImageAspectFlags        aspect,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, // VkPipelineStageFlags        srcStageMask,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, // VkPipelineStageFlags        dstStageMask,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,          // VkAccessFlags            srcAccessMask,
                (VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                 VK_ACCESS_COLOR_ATTACHMENT_READ_BIT),    // VkAccessFlags            dstAccessMask,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout            oldLayout,
                colorLayout1);                            // VkImageLayout            newLayout,

            if (useDepth() || useStencil())
            {
                event[1] = makeEvent(vk, device);
                vk.cmdSetEvent(currentCmdBuffer, *event[1], VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT);

                const auto pSampleLocations = (useStdLocations() ? nullptr : &sampleLocationsInfo[0]);

                recordWaitEventWithImage(
                    vk, currentCmdBuffer, *event[1], *m_depthStencilImage,
                    getImageAspectFlags(m_depthStencilFormat),    // VkImageAspectFlags        aspect,
                    VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,    // VkPipelineStageFlags        srcStageMask,
                    VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,   // VkPipelineStageFlags        dstStageMask,
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags            srcAccessMask,
                    (VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                     VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT),    // VkAccessFlags            dstAccessMask,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, // VkImageLayout            oldLayout,
                    depthStencilLayout1,                              // VkImageLayout            newLayout,
                    pSampleLocations);
            }
        }

        // Second render pass
        if (useSecondaryCmdBuffer())
        {
            rt[1].recordBeginRenderPass(vk, currentCmdBuffer, renderArea, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS,
                                        useStdLocations());
            vk.cmdExecuteCommands(currentCmdBuffer, 1u, &secondaryCmdBuffer[1].get());
            rt[1].endRenderPass(vk, currentCmdBuffer);
        }
        else
        {
            rt[1].recordBeginRenderPass(vk, currentCmdBuffer, renderArea, VK_SUBPASS_CONTENTS_INLINE,
                                        useStdLocations());
            recordSecondPassContents(currentCmdBuffer, pipelines[1], sampleLocationsInfo[1], clearColor1,
                                     clearDepthStencil0, scissor);
            rt[1].endRenderPass(vk, currentCmdBuffer);
        }

        // Color/Resolve image -> host buffer
        {
            const VkImage sourceImage = (isMSAA() ? *m_resolveImage : *m_colorImage);

            recordCopyImageToBuffer(vk, currentCmdBuffer, m_renderSize, sourceImage, *m_colorBuffer, colorLayout1);
        }

        endCommandBuffer(vk, currentCmdBuffer);

        // Submit work
        {
            const Unique<VkFence> fence(createFence(vk, device));
            const VkCommandBuffer buffers[NUM_PASSES] = {
                *cmdBuffer[0],
                *cmdBuffer[1],
            };

            const VkSubmitInfo submitInfo = {
                VK_STRUCTURE_TYPE_SUBMIT_INFO, // VkStructureType                sType;
                nullptr,                       // const void*                    pNext;
                0u,                            // uint32_t                       waitSemaphoreCount;
                nullptr,                       // const VkSemaphore*             pWaitSemaphores;
                nullptr,                       // const VkPipelineStageFlags*    pWaitDstStageMask;
                DE_LENGTH_OF_ARRAY(buffers),   // uint32_t                       commandBufferCount;
                buffers,                       // const VkCommandBuffer*         pCommandBuffers;
                0u,                            // uint32_t                       signalSemaphoreCount;
                nullptr,                       // const VkSemaphore*             pSignalSemaphores;
            };
            VK_CHECK(vk.queueSubmit(m_context.getUniversalQueue(), 1u, &submitInfo, *fence));
            VK_CHECK(vk.waitForFences(device, 1u, &fence.get(), true, ~0ull));
        }

        invalidateAlloc(vk, device, *m_colorBufferAlloc);
    }

    void recordFirstPassContents(const VkCommandBuffer cmdBuffer, const GraphicsPipelineWrapper &pipeline,
                                 const VkSampleLocationsInfoEXT &sampleLocationsInfo)
    {
        const DeviceInterface &vk = m_context.getDeviceInterface();

        vk.cmdBindVertexBuffers(cmdBuffer, /*first binding*/ 0u, /*num bindings*/ 1u, &m_vertexBuffer.get(),
                                /*offsets*/ &ZERO);
        pipeline.bind(cmdBuffer);

        if (useDynamicState())
        {
            DE_ASSERT(!useStdLocations());
            vk.cmdSetSampleLocationsEXT(cmdBuffer, &sampleLocationsInfo);
        }

        if (m_params.clears == TEST_CLEARS_NO_CLEAR)
            vk.cmdDraw(cmdBuffer, m_numVertices, /*instance count*/ 1u, /*first vertex*/ 0u,
                       /*first instance*/ 0u); // left shape only
        else
            vk.cmdDraw(cmdBuffer, m_numVertices, /*instance count*/ NUM_PASSES, /*first vertex*/ 0u,
                       /*first instance*/ 0u); // both shapes
    }

    void recordSecondPassContents(const VkCommandBuffer cmdBuffer, const GraphicsPipelineWrapper &pipeline,
                                  const VkSampleLocationsInfoEXT &sampleLocationsInfo, const VkClearValue &clearColor,
                                  const VkClearValue &clearDepthStencil, const VkRect2D &clearRect)
    {
        const DeviceInterface &vk = m_context.getDeviceInterface();

        vk.cmdBindVertexBuffers(cmdBuffer, /*first binding*/ 0u, /*num bindings*/ 1u, &m_vertexBuffer.get(),
                                /*offsets*/ &ZERO);
        pipeline.bind(cmdBuffer);

        if (m_params.clears == TEST_CLEARS_CMD_CLEAR_ATTACHMENTS)
            recordClearAttachments(vk, cmdBuffer, 0u, clearColor, m_depthStencilAspect, clearDepthStencil, clearRect);

        if (useDynamicState())
        {
            DE_ASSERT(!useStdLocations());
            vk.cmdSetSampleLocationsEXT(cmdBuffer, &sampleLocationsInfo);
        }

        // Draw the right shape only
        vk.cmdDraw(cmdBuffer, m_numVertices, /*instance count*/ 1u, /*first vertex*/ 0u, /*first instance*/ 1u);
    }

    //! Draw two shapes in two subpasses of the same render pass
    void drawSubpasses(void)
    {
        DE_ASSERT(m_params.clears != TEST_CLEARS_CMD_CLEAR_IMAGE);        // not possible in a render pass
        DE_ASSERT(m_params.clears != TEST_CLEARS_LOAD_OP_CLEAR);          // can't specify a load op for a subpass
        DE_ASSERT((m_params.options & TEST_OPTION_WAIT_EVENTS_BIT) == 0); // can't change layouts inside a subpass

        const InstanceInterface &vki          = m_context.getInstanceInterface();
        const DeviceInterface &vk             = m_context.getDeviceInterface();
        const VkPhysicalDevice physicalDevice = m_context.getPhysicalDevice();
        const VkDevice device                 = m_context.getDevice();
        const VkViewport viewport             = makeViewport(m_renderSize);
        const VkRect2D renderArea             = makeRect2D(m_renderSize);
        const VkRect2D scissor                = makeRect2D(m_renderSize);
        const ShaderWrapper vertexModule(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("vert"), 0u));
        const ShaderWrapper fragmentModule(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("frag"), 0u));
        const PipelineLayoutWrapper pipelineLayout(m_params.pipelineConstructionType, vk, device);
        const VkClearValue clearColor0        = makeClearValueColor(CLEAR_COLOR_0);
        const VkClearValue clearColor1        = makeClearValueColor(CLEAR_COLOR_1);
        const VkClearValue clearDepthStencil0 = makeClearValueDepthStencil(DEPTH_CLEAR, STENCIL_REFERENCE);
        const VkSampleLocationsInfoEXT sampleLocationsInfo[NUM_PASSES] = {
            makeSampleLocationsInfo(m_pixelGrids[0]),
            makeSampleLocationsInfo(m_pixelGrids[useSameSamplePattern() ? 0 : 1]),
        };
        const Unique<VkCommandPool> cmdPool(createCommandPool(
            vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, m_context.getUniversalQueueFamilyIndex()));
        const Unique<VkCommandBuffer> cmdBuffer(makeCommandBuffer(vk, device, *cmdPool));
        Move<VkCommandBuffer> secondaryCmdBuffer[NUM_PASSES];
        RenderTarget rt;
        std::vector<GraphicsPipelineWrapper> pipelines;
        Move<VkEvent> event;

        // Layouts used in the second subpass
        const VkImageLayout colorLayout1        = useGeneralLayout() && !(useDepth() || useStencil()) ?
                                                      VK_IMAGE_LAYOUT_GENERAL :
                                                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        const VkImageLayout depthStencilLayout1 = useGeneralLayout() && (useDepth() || useStencil()) ?
                                                      VK_IMAGE_LAYOUT_GENERAL :
                                                      VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        // Prepare the render pass
        {
            rt.addAttachment(*m_colorImage,                            // VkImage                        image
                             *m_colorImageView,                        // VkImageView                    imageView,
                             (VkAttachmentDescriptionFlags)0,          // VkAttachmentDescriptionFlags    flags,
                             m_colorFormat,                            // VkFormat                        format,
                             m_params.numSamples,                      // VkSampleCountFlagBits        numSamples,
                             VK_ATTACHMENT_LOAD_OP_CLEAR,              // VkAttachmentLoadOp            loadOp,
                             VK_ATTACHMENT_STORE_OP_STORE,             // VkAttachmentStoreOp            storeOp,
                             VK_ATTACHMENT_LOAD_OP_DONT_CARE,          // VkAttachmentLoadOp            stencilLoadOp,
                             VK_ATTACHMENT_STORE_OP_DONT_CARE,         // VkAttachmentStoreOp            stencilStoreOp,
                             VK_IMAGE_LAYOUT_UNDEFINED,                // VkImageLayout                initialLayout,
                             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout                finalLayout,
                             clearColor0);                             // VkClearValue                    clearValue,

            rt.addAttachment(*m_resolveImage,                  // VkImage                         image
                             *m_resolveImageView,              // VkImageView                     imageView,
                             (VkAttachmentDescriptionFlags)0,  // VkAttachmentDescriptionFlags    flags,
                             m_colorFormat,                    // VkFormat                        format,
                             VK_SAMPLE_COUNT_1_BIT,            // VkSampleCountFlagBits           numSamples,
                             VK_ATTACHMENT_LOAD_OP_DONT_CARE,  // VkAttachmentLoadOp              loadOp,
                             VK_ATTACHMENT_STORE_OP_STORE,     // VkAttachmentStoreOp             storeOp,
                             VK_ATTACHMENT_LOAD_OP_DONT_CARE,  // VkAttachmentLoadOp              stencilLoadOp,
                             VK_ATTACHMENT_STORE_OP_DONT_CARE, // VkAttachmentStoreOp             stencilStoreOp,
                             VK_IMAGE_LAYOUT_UNDEFINED,        // VkImageLayout                   initialLayout,
                             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout                   finalLayout,
                             VkClearValue());                          // VkClearValue                    clearValue,

            // First subpass
            rt.addSubpassColorAttachment(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

            if (useDepth() || useStencil())
            {
                const auto pInitialSampleLocations = (useStdLocations() ? nullptr : &sampleLocationsInfo[0]);

                rt.addAttachment(
                    *m_depthStencilImage,                             // VkImage                        image
                    *m_depthStencilImageView,                         // VkImageView                    imageView,
                    (VkAttachmentDescriptionFlags)0,                  // VkAttachmentDescriptionFlags    flags,
                    m_depthStencilFormat,                             // VkFormat                        format,
                    m_params.numSamples,                              // VkSampleCountFlagBits        numSamples,
                    VK_ATTACHMENT_LOAD_OP_CLEAR,                      // VkAttachmentLoadOp            loadOp,
                    VK_ATTACHMENT_STORE_OP_STORE,                     // VkAttachmentStoreOp            storeOp,
                    VK_ATTACHMENT_LOAD_OP_CLEAR,                      // VkAttachmentLoadOp            stencilLoadOp,
                    VK_ATTACHMENT_STORE_OP_STORE,                     // VkAttachmentStoreOp            stencilStoreOp,
                    VK_IMAGE_LAYOUT_UNDEFINED,                        // VkImageLayout                initialLayout,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, // VkImageLayout                finalLayout,
                    clearDepthStencil0,                               // VkClearValue                    clearValue,
                    pInitialSampleLocations); // VkSampleLocationsInfoEXT*    pInitialSampleLocations

                rt.addSubpassDepthStencilAttachment(2u, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                                    pInitialSampleLocations);
            }

            // Second subpass
            rt.nextSubpass();

            if (isMSAA())
            {
                rt.addSubpassColorAttachmentWithResolve(0u, colorLayout1, 1u, colorLayout1);
            }
            else
            {
                rt.addSubpassColorAttachment(0u, colorLayout1);
            }

            if (useDepth() || useStencil())
            {
                const auto pSampleLocations = (useStdLocations() ? nullptr : &sampleLocationsInfo[1]);
                rt.addSubpassDepthStencilAttachment(2u, depthStencilLayout1, pSampleLocations);
            }

            rt.bake(vk, device, m_params.pipelineConstructionType, m_renderSize);
        }

        // Pipelines
        pipelines.reserve(NUM_PASSES);
        if (useDynamicState())
        {
            DE_ASSERT(!useStdLocations());

            std::vector<VkDynamicState> dynamicState;
            dynamicState.push_back(VK_DYNAMIC_STATE_SAMPLE_LOCATIONS_EXT);

            for (uint32_t passNdx = 0; passNdx < NUM_PASSES; ++passNdx)
            {
                pipelines.emplace_back(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                       m_params.pipelineConstructionType);
                preparePipelineWrapper(pipelines.back(), dynamicState, pipelineLayout, rt.getRenderPass(), vertexModule,
                                       fragmentModule,
                                       /*subpass*/ passNdx, viewport, scissor, m_params.numSamples,
                                       /*use sample locations*/ true, makeEmptySampleLocationsInfo(), useDepth(),
                                       useStencil(), VERTEX_INPUT_VEC4_VEC4, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                                       stencilOpStateDrawOnce(), useFragmentShadingRate(), useStdLocations());
            }
        }
        else
            for (uint32_t passNdx = 0; passNdx < NUM_PASSES; ++passNdx)
            {
                pipelines.emplace_back(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                       m_params.pipelineConstructionType);
                preparePipelineWrapper(pipelines.back(), std::vector<VkDynamicState>(), pipelineLayout,
                                       rt.getRenderPass(), vertexModule, fragmentModule,
                                       /*subpass*/ passNdx, viewport, scissor, m_params.numSamples,
                                       /*use sample locations*/ true, sampleLocationsInfo[passNdx], useDepth(),
                                       useStencil(), VERTEX_INPUT_VEC4_VEC4, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                                       stencilOpStateDrawOnce(), useFragmentShadingRate(), useStdLocations());
            }

        // Record secondary command buffers

        if (useSecondaryCmdBuffer())
        {
            secondaryCmdBuffer[0] = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);
            secondaryCmdBuffer[1] = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);

            // First subpass contents
            beginSecondaryCommandBuffer(vk, *secondaryCmdBuffer[0], rt.getRenderPassWrapper(), /*subpass*/ 0u,
                                        m_params.numSamples, m_params.pipelineConstructionType);
            recordFirstPassContents(*secondaryCmdBuffer[0], pipelines[0], sampleLocationsInfo[0]);
            endCommandBuffer(vk, *secondaryCmdBuffer[0]);

            // Second subpass contents
            beginSecondaryCommandBuffer(vk, *secondaryCmdBuffer[1], rt.getRenderPassWrapper(), /*subpass*/ 1u,
                                        m_params.numSamples, m_params.pipelineConstructionType);
            recordSecondPassContents(*secondaryCmdBuffer[1], pipelines[1], sampleLocationsInfo[1], clearColor1,
                                     clearDepthStencil0, scissor);
            endCommandBuffer(vk, *secondaryCmdBuffer[1]);
        }

        // Record primary command buffer

        beginCommandBuffer(vk, *cmdBuffer);

        if (useSecondaryCmdBuffer())
        {
            rt.recordBeginRenderPass(vk, *cmdBuffer, renderArea, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS,
                                     useStdLocations());
            vk.cmdExecuteCommands(*cmdBuffer, 1u, &secondaryCmdBuffer[0].get());

            rt.nextSubpass(vk, *cmdBuffer, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
            vk.cmdExecuteCommands(*cmdBuffer, 1u, &secondaryCmdBuffer[1].get());
        }
        else
        {
            rt.recordBeginRenderPass(vk, *cmdBuffer, renderArea, VK_SUBPASS_CONTENTS_INLINE, useStdLocations());
            recordFirstPassContents(*cmdBuffer, pipelines[0], sampleLocationsInfo[0]);

            rt.nextSubpass(vk, *cmdBuffer, VK_SUBPASS_CONTENTS_INLINE);
            recordSecondPassContents(*cmdBuffer, pipelines[1], sampleLocationsInfo[1], clearColor1, clearDepthStencil0,
                                     scissor);
        }

        rt.endRenderPass(vk, *cmdBuffer);

        // Color/Resolve image -> host buffer
        {
            const VkImage sourceImage = (isMSAA() ? *m_resolveImage : *m_colorImage);

            recordCopyImageToBuffer(vk, *cmdBuffer, m_renderSize, sourceImage, *m_colorBuffer);
        }

        endCommandBuffer(vk, *cmdBuffer);

        submitCommandsAndWait(vk, device, m_context.getUniversalQueue(), *cmdBuffer);
        invalidateAlloc(vk, device, *m_colorBufferAlloc);
    }

    //! Draw two shapes within the same subpass of a renderpass
    void drawSameSubpass(void)
    {
        DE_ASSERT(m_params.clears != TEST_CLEARS_CMD_CLEAR_IMAGE);           // not possible in a render pass
        DE_ASSERT(m_params.clears != TEST_CLEARS_LOAD_OP_CLEAR);             // can't specify a load op for a subpass
        DE_ASSERT((m_params.options & TEST_OPTION_WAIT_EVENTS_BIT) == 0);    // can't change layouts inside a subpass
        DE_ASSERT((m_params.options & TEST_OPTION_GENERAL_LAYOUT_BIT) == 0); // can't change layouts inside a subpass

        const InstanceInterface &vki          = m_context.getInstanceInterface();
        const DeviceInterface &vk             = m_context.getDeviceInterface();
        const VkPhysicalDevice physicalDevice = m_context.getPhysicalDevice();
        const VkDevice device                 = m_context.getDevice();
        const VkViewport viewport             = makeViewport(m_renderSize);
        const VkRect2D renderArea             = makeRect2D(m_renderSize);
        const VkRect2D scissor                = makeRect2D(m_renderSize);
        const ShaderWrapper vertexModule(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("vert"), 0u));
        const ShaderWrapper fragmentModule(ShaderWrapper(vk, device, m_context.getBinaryCollection().get("frag"), 0u));
        const PipelineLayoutWrapper pipelineLayout(m_params.pipelineConstructionType, vk, device);
        const VkClearValue clearColor0        = makeClearValueColor(CLEAR_COLOR_0);
        const VkClearValue clearColor1        = makeClearValueColor(CLEAR_COLOR_1);
        const VkClearValue clearDepthStencil0 = makeClearValueDepthStencil(DEPTH_CLEAR, STENCIL_REFERENCE);
        const VkSampleLocationsInfoEXT sampleLocationsInfo[NUM_PASSES] = {
            makeSampleLocationsInfo(m_pixelGrids[0]),
            makeSampleLocationsInfo(m_pixelGrids[useSameSamplePattern() ? 0 : 1]),
        };
        const Unique<VkCommandPool> cmdPool(createCommandPool(
            vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, m_context.getUniversalQueueFamilyIndex()));
        const Unique<VkCommandBuffer> cmdBuffer(makeCommandBuffer(vk, device, *cmdPool));
        Move<VkCommandBuffer> secondaryCmdBuffer;
        RenderTarget rt;
        std::vector<GraphicsPipelineWrapper> pipelines;
        Move<VkEvent> event;

        // Prepare the render pass
        {
            rt.addAttachment(*m_colorImage,                            // VkImage                        image
                             *m_colorImageView,                        // VkImageView                    imageView,
                             (VkAttachmentDescriptionFlags)0,          // VkAttachmentDescriptionFlags    flags,
                             m_colorFormat,                            // VkFormat                        format,
                             m_params.numSamples,                      // VkSampleCountFlagBits        numSamples,
                             VK_ATTACHMENT_LOAD_OP_CLEAR,              // VkAttachmentLoadOp            loadOp,
                             VK_ATTACHMENT_STORE_OP_STORE,             // VkAttachmentStoreOp            storeOp,
                             VK_ATTACHMENT_LOAD_OP_DONT_CARE,          // VkAttachmentLoadOp            stencilLoadOp,
                             VK_ATTACHMENT_STORE_OP_DONT_CARE,         // VkAttachmentStoreOp            stencilStoreOp,
                             VK_IMAGE_LAYOUT_UNDEFINED,                // VkImageLayout                initialLayout,
                             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout                finalLayout,
                             clearColor0);                             // VkClearValue                    clearValue,

            rt.addAttachment(*m_resolveImage,                          // VkImage                        image
                             *m_resolveImageView,                      // VkImageView                    imageView,
                             (VkAttachmentDescriptionFlags)0,          // VkAttachmentDescriptionFlags   flags,
                             m_colorFormat,                            // VkFormat                       format,
                             VK_SAMPLE_COUNT_1_BIT,                    // VkSampleCountFlagBits          numSamples,
                             VK_ATTACHMENT_LOAD_OP_DONT_CARE,          // VkAttachmentLoadOp             loadOp,
                             VK_ATTACHMENT_STORE_OP_STORE,             // VkAttachmentStoreOp            storeOp,
                             VK_ATTACHMENT_LOAD_OP_DONT_CARE,          // VkAttachmentLoadOp             stencilLoadOp,
                             VK_ATTACHMENT_STORE_OP_DONT_CARE,         // VkAttachmentStoreOp            stencilStoreOp,
                             VK_IMAGE_LAYOUT_UNDEFINED,                // VkImageLayout                  initialLayout,
                             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout                  finalLayout,
                             VkClearValue());                          // VkClearValue                   clearValue,

            if (isMSAA())
            {
                rt.addSubpassColorAttachmentWithResolve(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 1u,
                                                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            }
            else
            {
                rt.addSubpassColorAttachment(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            }

            if (useDepth() || useStencil())
            {
                const auto pInitialSampleLocations = (useStdLocations() ? nullptr : &sampleLocationsInfo[0]);

                rt.addAttachment(
                    *m_depthStencilImage,                             // VkImage                        image
                    *m_depthStencilImageView,                         // VkImageView                    imageView,
                    (VkAttachmentDescriptionFlags)0,                  // VkAttachmentDescriptionFlags    flags,
                    m_depthStencilFormat,                             // VkFormat                        format,
                    m_params.numSamples,                              // VkSampleCountFlagBits        numSamples,
                    VK_ATTACHMENT_LOAD_OP_CLEAR,                      // VkAttachmentLoadOp            loadOp,
                    VK_ATTACHMENT_STORE_OP_STORE,                     // VkAttachmentStoreOp            storeOp,
                    VK_ATTACHMENT_LOAD_OP_CLEAR,                      // VkAttachmentLoadOp            stencilLoadOp,
                    VK_ATTACHMENT_STORE_OP_STORE,                     // VkAttachmentStoreOp            stencilStoreOp,
                    VK_IMAGE_LAYOUT_UNDEFINED,                        // VkImageLayout                initialLayout,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, // VkImageLayout                finalLayout,
                    clearDepthStencil0,                               // VkClearValue                    clearValue,
                    pInitialSampleLocations); // VkSampleLocationsInfoEXT*    pInitialSampleLocations

                rt.addSubpassDepthStencilAttachment(2u, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                                    pInitialSampleLocations);
            }

            rt.bake(vk, device, m_params.pipelineConstructionType, m_renderSize);
        }

        // Pipelines
        pipelines.reserve(NUM_PASSES);
        if (useDynamicState())
        {
            DE_ASSERT(!useStdLocations());

            std::vector<VkDynamicState> dynamicState;
            dynamicState.push_back(VK_DYNAMIC_STATE_SAMPLE_LOCATIONS_EXT);

            for (uint32_t passNdx = 0; passNdx < NUM_PASSES; ++passNdx)
            {
                pipelines.emplace_back(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                       m_params.pipelineConstructionType);
                preparePipelineWrapper(pipelines.back(), dynamicState, pipelineLayout, rt.getRenderPass(), vertexModule,
                                       fragmentModule,
                                       /*subpass*/ 0u, viewport, scissor, m_params.numSamples,
                                       /*use sample locations*/ true, makeEmptySampleLocationsInfo(), useDepth(),
                                       useStencil(), VERTEX_INPUT_VEC4_VEC4, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                                       stencilOpStateDrawOnce(), useFragmentShadingRate(), useStdLocations());
            }
        }
        else
            for (uint32_t passNdx = 0; passNdx < NUM_PASSES; ++passNdx)
            {
                pipelines.emplace_back(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                       m_params.pipelineConstructionType);
                preparePipelineWrapper(pipelines.back(), std::vector<VkDynamicState>(), pipelineLayout,
                                       rt.getRenderPass(), vertexModule, fragmentModule,
                                       /*subpass*/ 0u, viewport, scissor, m_params.numSamples,
                                       /*use sample locations*/ true, sampleLocationsInfo[passNdx], useDepth(),
                                       useStencil(), VERTEX_INPUT_VEC4_VEC4, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                                       stencilOpStateDrawOnce(), useFragmentShadingRate(), useStdLocations());
            }

        // Record secondary command buffers

        if (useSecondaryCmdBuffer())
        {
            secondaryCmdBuffer = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);

            beginSecondaryCommandBuffer(vk, *secondaryCmdBuffer, rt.getRenderPassWrapper(), /*subpass*/ 0u,
                                        m_params.numSamples, m_params.pipelineConstructionType);
            recordFirstPassContents(*secondaryCmdBuffer, pipelines[0], sampleLocationsInfo[0]);
            recordSecondPassContents(*secondaryCmdBuffer, pipelines[1], sampleLocationsInfo[1], clearColor1,
                                     clearDepthStencil0, scissor);
            endCommandBuffer(vk, *secondaryCmdBuffer);
        }

        // Record primary command buffer

        beginCommandBuffer(vk, *cmdBuffer);

        if (useSecondaryCmdBuffer())
        {
            rt.recordBeginRenderPass(vk, *cmdBuffer, renderArea, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS,
                                     useStdLocations());
            vk.cmdExecuteCommands(*cmdBuffer, 1u, &secondaryCmdBuffer.get());
        }
        else
        {
            rt.recordBeginRenderPass(vk, *cmdBuffer, renderArea, VK_SUBPASS_CONTENTS_INLINE, useStdLocations());
            recordFirstPassContents(*cmdBuffer, pipelines[0], sampleLocationsInfo[0]);
            recordSecondPassContents(*cmdBuffer, pipelines[1], sampleLocationsInfo[1], clearColor1, clearDepthStencil0,
                                     scissor);
        }

        rt.endRenderPass(vk, *cmdBuffer);

        // Color/Resolve image -> host buffer
        {
            const VkImage sourceImage = (isMSAA() ? *m_resolveImage : *m_colorImage);

            recordCopyImageToBuffer(vk, *cmdBuffer, m_renderSize, sourceImage, *m_colorBuffer);
        }

        endCommandBuffer(vk, *cmdBuffer);

        submitCommandsAndWait(vk, device, m_context.getUniversalQueue(), *cmdBuffer);
        invalidateAlloc(vk, device, *m_colorBufferAlloc);
    }

    const TestParams m_params;
    const VkPhysicalDeviceSampleLocationsPropertiesEXT m_sampleLocationsProperties;
    const UVec2 m_renderSize;
    UVec2 m_gridSize;
    std::vector<MultisamplePixelGrid> m_pixelGrids;
    uint32_t m_numVertices;
    Move<VkBuffer> m_vertexBuffer;
    MovePtr<Allocation> m_vertexBufferAlloc;
    const VkFormat m_colorFormat;
    Move<VkImage> m_colorImage;
    Move<VkImageView> m_colorImageView;
    MovePtr<Allocation> m_colorImageAlloc;
    VkFormat m_depthStencilFormat;
    VkImageAspectFlags m_depthStencilAspect;
    Move<VkImage> m_depthStencilImage;
    Move<VkImageView> m_depthStencilImageView;
    MovePtr<Allocation> m_depthStencilImageAlloc;
    Move<VkImage> m_resolveImage;
    Move<VkImageView> m_resolveImageView;
    MovePtr<Allocation> m_resolveImageAlloc;
    Move<VkBuffer> m_colorBuffer;
    MovePtr<Allocation> m_colorBufferAlloc;
};

} // namespace Draw

class UnusedDepthAttachmentInstance : public TestInstance
{
public:
    UnusedDepthAttachmentInstance(Context &context) : TestInstance(context)
    {
    }

    tcu::TestStatus iterate() override;
};

tcu::TestStatus UnusedDepthAttachmentInstance::iterate()
{
    const InstanceInterface &vki          = m_context.getInstanceInterface();
    const DeviceInterface &vk             = m_context.getDeviceInterface();
    const VkPhysicalDevice physicalDevice = m_context.getPhysicalDevice();
    const VkDevice device                 = m_context.getDevice();
    Allocator &allocator                  = m_context.getDefaultAllocator();
    const VkQueue queue                   = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex       = m_context.getUniversalQueueFamilyIndex();
    auto &log                             = m_context.getTestContext().getLog();

    const tcu::IVec3 extent(32, 32, 1);
    const VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_4_BIT;
    const VkFormat colorFormat              = VK_FORMAT_R8G8B8A8_UNORM;
    const VkFormat depthStencilFormat       = findSupportedDepthStencilFormat(m_context, true, true);
    const VkRect2D renderArea               = makeRect2D(extent);
    const VkClearValue clearColor           = makeClearValueColor(CLEAR_COLOR_0);
    const VkClearValue clearDepthStencil    = makeClearValueDepthStencil(DEPTH_CLEAR, 0u);

    const VkSampleLocationEXT sampleLocations[4] = {{0.25f, 0.25f}, {0.75f, 0.25f}, {0.25f, 0.75f}, {0.75f, 0.75f}};
    VkSampleLocationsInfoEXT sampleLocationsInfo = initVulkanStructure();
    sampleLocationsInfo.sampleLocationsPerPixel  = sampleCount;
    sampleLocationsInfo.sampleLocationGridSize   = makeExtent2D(1u, 1u);
    sampleLocationsInfo.sampleLocationsCount     = 4u;
    sampleLocationsInfo.pSampleLocations         = sampleLocations;

    VkImageCreateInfo colorImageCreateInfo = initVulkanStructure();
    colorImageCreateInfo.imageType         = VK_IMAGE_TYPE_2D;
    colorImageCreateInfo.format            = colorFormat;
    colorImageCreateInfo.extent            = makeExtent3D(extent);
    colorImageCreateInfo.mipLevels         = 1u;
    colorImageCreateInfo.arrayLayers       = 1u;
    colorImageCreateInfo.samples           = sampleCount;
    colorImageCreateInfo.tiling            = VK_IMAGE_TILING_OPTIMAL;
    colorImageCreateInfo.usage             = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    colorImageCreateInfo.sharingMode       = VK_SHARING_MODE_EXCLUSIVE;
    colorImageCreateInfo.initialLayout     = VK_IMAGE_LAYOUT_UNDEFINED;
    const ImageWithMemory colorImage(vk, device, allocator, colorImageCreateInfo, MemoryRequirement::Any);
    const auto colorImageView = makeImageView(vk, device, *colorImage, VK_IMAGE_VIEW_TYPE_2D, colorFormat,
                                              makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u));

    VkImageCreateInfo depthStencilImageCreateInfo = colorImageCreateInfo;
    depthStencilImageCreateInfo.flags             = VK_IMAGE_CREATE_SAMPLE_LOCATIONS_COMPATIBLE_DEPTH_BIT_EXT;
    depthStencilImageCreateInfo.format            = depthStencilFormat;
    depthStencilImageCreateInfo.usage             = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    const ImageWithMemory depthStencilImage(vk, device, allocator, depthStencilImageCreateInfo, MemoryRequirement::Any);
    const auto depthStencilImageView = makeImageView(
        vk, device, *depthStencilImage, VK_IMAGE_VIEW_TYPE_2D, depthStencilFormat,
        makeImageSubresourceRange(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u, 0u, 1u));

    const ImageWithBuffer resolveImage(vk, device, allocator, makeExtent3D(extent), colorFormat,
                                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                       VK_IMAGE_TYPE_2D);

    RenderTarget depthTarget;
    depthTarget.addAttachment(*colorImage, *colorImageView, 0u, colorFormat, sampleCount, VK_ATTACHMENT_LOAD_OP_CLEAR,
                              VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                              VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
                              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, clearColor);
    depthTarget.addAttachment(resolveImage.getImage(), resolveImage.getImageView(), 0u, colorFormat,
                              VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                              VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                              VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, clearColor);
    depthTarget.addAttachment(
        *depthStencilImage, *depthStencilImageView, 0u, depthStencilFormat, sampleCount, VK_ATTACHMENT_LOAD_OP_CLEAR,
        VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, clearDepthStencil);
    depthTarget.addSubpassColorAttachmentWithResolve(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 1u,
                                                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    depthTarget.addSubpassDepthStencilAttachment(2u, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                                 &sampleLocationsInfo);
    depthTarget.bake(vk, device, PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC, extent.swizzle(0, 1).asUint());

    RenderTarget unusedTarget;
    unusedTarget.addAttachment(*depthStencilImage, *depthStencilImageView, 0u, depthStencilFormat, sampleCount,
                               VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_LOAD,
                               VK_ATTACHMENT_STORE_OP_STORE, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                               VK_IMAGE_LAYOUT_GENERAL, clearDepthStencil);
    unusedTarget.bake(vk, device, PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC, extent.swizzle(0, 1).asUint());

    RenderTarget verifyTarget;
    verifyTarget.addAttachment(*colorImage, *colorImageView, 0u, colorFormat, sampleCount, VK_ATTACHMENT_LOAD_OP_CLEAR,
                               VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                               VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, clearColor);
    verifyTarget.addAttachment(resolveImage.getImage(), resolveImage.getImageView(), 0u, colorFormat,
                               VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE,
                               VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                               VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, clearColor);
    verifyTarget.addAttachment(*depthStencilImage, *depthStencilImageView, 0u, depthStencilFormat, sampleCount,
                               VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                               VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                               VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, clearDepthStencil);
    verifyTarget.addSubpassColorAttachmentWithResolve(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 1u,
                                                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    verifyTarget.addSubpassDepthStencilAttachment(2u, VK_IMAGE_LAYOUT_GENERAL, &sampleLocationsInfo);
    verifyTarget.bake(vk, device, PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC, extent.swizzle(0, 1).asUint());

    const ShaderWrapper vertexModule(vk, device, m_context.getBinaryCollection().get("vert"));
    const ShaderWrapper fragmentModule(vk, device, m_context.getBinaryCollection().get("frag"));
    const PipelineLayoutWrapper pipelineLayout(PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC, vk, device);
    GraphicsPipelineWrapper pipeline(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                     PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC);
    preparePipelineWrapper(pipeline, std::vector<VkDynamicState>(), pipelineLayout, depthTarget.getRenderPass(),
                           vertexModule, fragmentModule, 0u, makeViewport(extent), renderArea, sampleCount, true,
                           sampleLocationsInfo, true, false, VERTEX_INPUT_NONE, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
                           stencilOpStateIncrement(), false, false);

    const auto cmdPool   = makeCommandPool(vk, device, queueFamilyIndex);
    const auto cmdBuffer = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vk, *cmdBuffer);

    depthTarget.recordBeginRenderPass(vk, *cmdBuffer, renderArea, VK_SUBPASS_CONTENTS_INLINE, false);
    pipeline.bind(*cmdBuffer);
    vk.cmdDraw(*cmdBuffer, 4u, 1u, 0u, 0u);
    depthTarget.endRenderPass(vk, *cmdBuffer);

    const auto preUnusedBarrier =
        makeMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                          VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
    cmdPipelineMemoryBarrier(vk, *cmdBuffer,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, &preUnusedBarrier);

    VkSampleLocationEXT initialSampleLocations[4];
    std::memcpy(initialSampleLocations, sampleLocations, sizeof(sampleLocations));

    VkAttachmentSampleLocationsEXT attachmentSampleLocations       = {};
    attachmentSampleLocations.attachmentIndex                      = 0u;
    attachmentSampleLocations.sampleLocationsInfo                  = sampleLocationsInfo;
    attachmentSampleLocations.sampleLocationsInfo.pSampleLocations = initialSampleLocations;

    VkRenderPassSampleLocationsBeginInfoEXT sampleLocationsBeginInfo = initVulkanStructure();
    sampleLocationsBeginInfo.attachmentInitialSampleLocationsCount   = 1u;
    sampleLocationsBeginInfo.pAttachmentInitialSampleLocations       = &attachmentSampleLocations;

    unusedTarget.getRenderPassWrapper().begin(vk, *cmdBuffer, renderArea, 0u, nullptr, VK_SUBPASS_CONTENTS_INLINE,
                                              &sampleLocationsBeginInfo);
    std::memset(initialSampleLocations, 0xff, sizeof(initialSampleLocations));
    std::memset(&attachmentSampleLocations, 0xff, sizeof(attachmentSampleLocations));
    std::memset(&sampleLocationsBeginInfo, 0xff, sizeof(sampleLocationsBeginInfo));
    unusedTarget.endRenderPass(vk, *cmdBuffer);

    const auto postUnusedBarrier =
        makeMemoryBarrier(VK_ACCESS_MEMORY_WRITE_BIT,
                          VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    cmdPipelineMemoryBarrier(vk, *cmdBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                             &postUnusedBarrier);

    verifyTarget.recordBeginRenderPass(vk, *cmdBuffer, renderArea, VK_SUBPASS_CONTENTS_INLINE, false);
    pipeline.bind(*cmdBuffer);
    vk.cmdDraw(*cmdBuffer, 4u, 1u, 0u, 1u);
    verifyTarget.endRenderPass(vk, *cmdBuffer);

    copyImageToBuffer(vk, *cmdBuffer, resolveImage.getImage(), resolveImage.getBuffer(), extent.swizzle(0, 1));
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    invalidateAlloc(vk, device, resolveImage.getBufferAllocation());

    const auto tcuFormat = mapVkFormat(colorFormat);
    const tcu::ConstPixelBufferAccess result(tcuFormat, extent, resolveImage.getBufferAllocation().getHostPtr());

    tcu::TextureLevel referenceLevel(tcuFormat, extent.x(), extent.y());
    const tcu::PixelBufferAccess reference = referenceLevel.getAccess();
    tcu::clear(tcu::getSubregion(reference, 0, 0, extent.x() / 2, extent.y()), CLEAR_COLOR_0);
    tcu::clear(tcu::getSubregion(reference, extent.x() / 2, 0, extent.x() / 2, extent.y()), Vec4(1.0f));

    const Vec4 threshold(0.0f);
    if (!tcu::floatThresholdCompare(log, "Result", "", reference, result, threshold, tcu::COMPARE_LOG_ON_ERROR))
        return tcu::TestStatus::fail("Fail");

    return tcu::TestStatus::pass("Pass");
}

class UnusedDepthAttachmentCase : public TestCase
{
public:
    UnusedDepthAttachmentCase(tcu::TestContext &testCtx, const std::string &name) : TestCase(testCtx, name)
    {
    }

    void initPrograms(SourceCollections &programCollection) const override;
    void checkSupport(Context &context) const override;

    TestInstance *createInstance(Context &context) const override
    {
        return new UnusedDepthAttachmentInstance(context);
    }
};

void UnusedDepthAttachmentCase::initPrograms(SourceCollections &programCollection) const
{
    std::ostringstream vert;
    vert << "#version 450\n"
         << "void main() {\n"
         << "    vec2 pos = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));\n"
         << "    if (gl_InstanceIndex == 0)\n"
         << "        gl_Position = vec4(pos.x - 1.0f, pos.y * 2.0f - 1.0f, 0.25f, 1.0f);\n"
         << "    else\n"
         << "        gl_Position = vec4(pos * 2.0f - 1.0f, 0.5f, 1.0f);\n"
         << "}\n";
    programCollection.glslSources.add("vert") << glu::VertexSource(vert.str());

    std::ostringstream frag;
    frag << "#version 450\n"
         << "layout(location = 0) out vec4 outColor;\n"
         << "void main() {\n"
         << "    outColor = vec4(1.0f);\n"
         << "}\n";
    programCollection.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

void UnusedDepthAttachmentCase::checkSupport(Context &context) const
{
    checkSampleLocationsExt(context);
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SAMPLE_RATE_SHADING);

    VkImageFormatProperties imageFormatProperties;
    const VkResult result = context.getInstanceInterface().getPhysicalDeviceImageFormatProperties(
        context.getPhysicalDevice(), findSupportedDepthStencilFormat(context, true, true), VK_IMAGE_TYPE_2D,
        VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        VK_IMAGE_CREATE_SAMPLE_LOCATIONS_COMPATIBLE_DEPTH_BIT_EXT, &imageFormatProperties);
    if (result != VK_SUCCESS || (imageFormatProperties.sampleCounts & VK_SAMPLE_COUNT_4_BIT) == 0u)
        TCU_THROW(NotSupportedError, "Format does not support required sample count");
}

struct GroupParams
{
    PipelineConstructionType pipelineConstructionType;
    bool useFragmentShadingRate;
    bool useStdLocations;
};

void createTestsInGroup(tcu::TestCaseGroup *rootGroup, GroupParams groupParams)
{
    const auto &pipelineConstructionType = groupParams.pipelineConstructionType;
    const auto &useFragmentShadingRate   = groupParams.useFragmentShadingRate;
    const auto &useStdLocations          = groupParams.useStdLocations;

    // Queries
    if (!useFragmentShadingRate && !useStdLocations &&
        (pipelineConstructionType == PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC))
    {
        MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(rootGroup->getTestContext(), "query"));

        addFunctionCase(group.get(), "sample_locations_properties", checkSampleLocationsExt,
                        testQuerySampleLocationProperties);
        addFunctionCase(group.get(), "multisample_properties", checkSampleLocationsExt, testQueryMultisampleProperties);

        rootGroup->addChild(group.release());
    }

    const VkSampleCountFlagBits sampleCountRange[] = {
        VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_2_BIT,  VK_SAMPLE_COUNT_4_BIT,
        VK_SAMPLE_COUNT_8_BIT, VK_SAMPLE_COUNT_16_BIT,
        // There are no implementations that support 32 or 64 programmable samples currently
    };

    // Verify custom sample locations and interpolation
    {
        using namespace VerifySamples;

        MovePtr<tcu::TestCaseGroup> groupLocation(
            new tcu::TestCaseGroup(rootGroup->getTestContext(), "verify_location"));
        MovePtr<tcu::TestCaseGroup> groupInterpolation(
            new tcu::TestCaseGroup(rootGroup->getTestContext(), "verify_interpolation"));

        for (const VkSampleCountFlagBits *pLoopNumSamples = sampleCountRange;
             pLoopNumSamples < DE_ARRAY_END(sampleCountRange); ++pLoopNumSamples)
        {
            addCases<VerifyLocationTest>(groupLocation.get(), *pLoopNumSamples, pipelineConstructionType,
                                         useFragmentShadingRate, useStdLocations, addProgramsVerifyLocationGeometry,
                                         true);
            addCases<VerifyInterpolationTest>(groupInterpolation.get(), *pLoopNumSamples, pipelineConstructionType,
                                              useFragmentShadingRate, useStdLocations, addProgramsVerifyInterpolation,
                                              false);
        }

        rootGroup->addChild(groupLocation.release());
        rootGroup->addChild(groupInterpolation.release());
    }

    // Draw with custom samples and various options
    {
        using namespace Draw;

        const uint32_t globalOption =
            ((useFragmentShadingRate ? static_cast<uint32_t>(TEST_OPTION_FRAGMENT_SHADING_RATE_BIT) : 0u) |
             (useStdLocations ? static_cast<uint32_t>(TEST_OPTION_STD_SAMPLE_LOCATIONS_BIT) : 0u));

        std::vector<uint32_t> optionSets;

        if (useStdLocations)
        {
            const auto baseOptions = (globalOption | TEST_OPTION_SAME_PATTERN_BIT);

            optionSets.push_back(baseOptions);
            optionSets.push_back(baseOptions | TEST_OPTION_SECONDARY_COMMAND_BUFFER_BIT);
            optionSets.push_back(baseOptions | TEST_OPTION_GENERAL_LAYOUT_BIT);
            optionSets.push_back(baseOptions | TEST_OPTION_GENERAL_LAYOUT_BIT |
                                 TEST_OPTION_SECONDARY_COMMAND_BUFFER_BIT);
            optionSets.push_back(baseOptions | TEST_OPTION_WAIT_EVENTS_BIT);
            optionSets.push_back(baseOptions | TEST_OPTION_WAIT_EVENTS_BIT | TEST_OPTION_GENERAL_LAYOUT_BIT);
            optionSets.push_back(baseOptions | TEST_OPTION_WAIT_EVENTS_BIT | TEST_OPTION_GENERAL_LAYOUT_BIT |
                                 TEST_OPTION_SECONDARY_COMMAND_BUFFER_BIT);
        }
        else
        {
            optionSets.push_back(globalOption | TEST_OPTION_SAME_PATTERN_BIT);
            optionSets.push_back(globalOption | 0u);
            optionSets.push_back(globalOption | TEST_OPTION_DYNAMIC_STATE_BIT);
            optionSets.push_back(globalOption | TEST_OPTION_SECONDARY_COMMAND_BUFFER_BIT);
            optionSets.push_back(globalOption | TEST_OPTION_DYNAMIC_STATE_BIT |
                                 TEST_OPTION_SECONDARY_COMMAND_BUFFER_BIT);
            optionSets.push_back(globalOption | TEST_OPTION_GENERAL_LAYOUT_BIT);
            optionSets.push_back(globalOption | TEST_OPTION_GENERAL_LAYOUT_BIT | TEST_OPTION_DYNAMIC_STATE_BIT);
            optionSets.push_back(globalOption | TEST_OPTION_GENERAL_LAYOUT_BIT |
                                 TEST_OPTION_SECONDARY_COMMAND_BUFFER_BIT);
            optionSets.push_back(globalOption | TEST_OPTION_GENERAL_LAYOUT_BIT | TEST_OPTION_DYNAMIC_STATE_BIT |
                                 TEST_OPTION_SECONDARY_COMMAND_BUFFER_BIT);
            optionSets.push_back(globalOption | TEST_OPTION_WAIT_EVENTS_BIT);
            optionSets.push_back(globalOption | TEST_OPTION_WAIT_EVENTS_BIT | TEST_OPTION_GENERAL_LAYOUT_BIT);
            optionSets.push_back(globalOption | TEST_OPTION_WAIT_EVENTS_BIT | TEST_OPTION_GENERAL_LAYOUT_BIT |
                                 TEST_OPTION_SECONDARY_COMMAND_BUFFER_BIT);
        }

        const struct
        {
            TestDrawIn drawIn;
            TestClears clears;
        } drawClearSets[] = {
            {TEST_DRAW_IN_RENDER_PASSES, TEST_CLEARS_NO_CLEAR},
            {TEST_DRAW_IN_RENDER_PASSES, TEST_CLEARS_LOAD_OP_CLEAR},
            {TEST_DRAW_IN_RENDER_PASSES, TEST_CLEARS_CMD_CLEAR_ATTACHMENTS},
            {TEST_DRAW_IN_RENDER_PASSES, TEST_CLEARS_CMD_CLEAR_IMAGE},
            {TEST_DRAW_IN_SUBPASSES, TEST_CLEARS_NO_CLEAR},
            {TEST_DRAW_IN_SUBPASSES, TEST_CLEARS_CMD_CLEAR_ATTACHMENTS},
            {TEST_DRAW_IN_SAME_SUBPASS, TEST_CLEARS_NO_CLEAR},
            {TEST_DRAW_IN_SAME_SUBPASS, TEST_CLEARS_CMD_CLEAR_ATTACHMENTS},
        };

        const TestImageAspect aspectRange[] = {
            TEST_IMAGE_ASPECT_COLOR,
            TEST_IMAGE_ASPECT_DEPTH,
            TEST_IMAGE_ASPECT_STENCIL,
        };

        MovePtr<tcu::TestCaseGroup> drawGroup(new tcu::TestCaseGroup(rootGroup->getTestContext(), "draw"));
        for (const TestImageAspect *pLoopImageAspect = aspectRange; pLoopImageAspect != DE_ARRAY_END(aspectRange);
             ++pLoopImageAspect)
        {
            MovePtr<tcu::TestCaseGroup> aspectGroup(
                new tcu::TestCaseGroup(drawGroup->getTestContext(), getString(*pLoopImageAspect)));
            for (const VkSampleCountFlagBits *pLoopNumSamples = sampleCountRange;
                 pLoopNumSamples < DE_ARRAY_END(sampleCountRange); ++pLoopNumSamples)
            {
                MovePtr<tcu::TestCaseGroup> samplesGroup(
                    new tcu::TestCaseGroup(aspectGroup->getTestContext(), getString(*pLoopNumSamples).c_str()));

                for (uint32_t loopDrawSetNdx = 0u; loopDrawSetNdx < DE_LENGTH_OF_ARRAY(drawClearSets); ++loopDrawSetNdx)
                    for (const auto optionSet : optionSets)
                    {
                        const TestParams params{
                            pipelineConstructionType,             // PipelineConstructionType pipelineConstructionType;
                            *pLoopNumSamples,                     // VkSampleCountFlagBits numSamples;
                            optionSet,                            // TestOptionFlags options;
                            drawClearSets[loopDrawSetNdx].drawIn, // TestDrawIn drawIn;
                            drawClearSets[loopDrawSetNdx].clears, // TestClears clears;
                            *pLoopImageAspect,                    // TestImageAspect imageAspect;
                        };

                        // Filter out incompatible parameter combinations
                        if (params.imageAspect != TEST_IMAGE_ASPECT_COLOR)
                        {
                            // If the sample pattern is changed, the D/S image must be cleared or the result is undefined
                            if (((params.options & TEST_OPTION_SAME_PATTERN_BIT) == 0u) &&
                                (params.clears == TEST_CLEARS_NO_CLEAR))
                                continue;
                        }

                        // We are using events to change image layout and this is only allowed outside a render pass
                        if (((params.options & TEST_OPTION_WAIT_EVENTS_BIT) != 0u) &&
                            (params.drawIn != TEST_DRAW_IN_RENDER_PASSES))
                            continue;

                        // Can't change image layout inside a subpass
                        if (((params.options & TEST_OPTION_GENERAL_LAYOUT_BIT) != 0u) &&
                            (params.drawIn == TEST_DRAW_IN_SAME_SUBPASS))
                            continue;

                        std::ostringstream caseName;
                        caseName << getString(params.drawIn) << "_" << getString(params.clears)
                                 << (params.options != 0 ? "_" : "") << getTestOptionFlagsString(params.options);

                        addInstanceTestCaseWithPrograms<DrawTest>(samplesGroup.get(), caseName.str().c_str(),
                                                                  checkSupportDrawTests, initPrograms, params);
                    }
                aspectGroup->addChild(samplesGroup.release());
            }
            drawGroup->addChild(aspectGroup.release());
        }
        rootGroup->addChild(drawGroup.release());
    }

    if (!useFragmentShadingRate && !useStdLocations &&
        (pipelineConstructionType == PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC))
    {
        MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(rootGroup->getTestContext(), "misc"));

        group->addChild(new UnusedDepthAttachmentCase(rootGroup->getTestContext(), "unused_depth_attachment"));

        rootGroup->addChild(group.release());
    }
}

} // namespace

tcu::TestCaseGroup *createMultisampleSampleLocationsTests(tcu::TestContext &testCtx,
                                                          PipelineConstructionType pipelineConstructionType,
                                                          bool useFragmentShadingRate, bool useStdLocations)
{
    const auto groupName = (useStdLocations ? "std_sample_locations" : "sample_locations_ext");
    const GroupParams groupParams{pipelineConstructionType, useFragmentShadingRate, useStdLocations};

    return createTestGroup(testCtx, groupName, createTestsInGroup, groupParams);
}

} // namespace pipeline
} // namespace vkt
