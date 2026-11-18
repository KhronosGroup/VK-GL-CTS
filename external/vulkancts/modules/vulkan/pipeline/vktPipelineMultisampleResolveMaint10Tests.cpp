/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2025 The Khronos Group Inc.
 * Copyright (c) 2025 Valve Corporation.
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
 * \file vktPipelineMultisampleResolveMaint10Tests.hpp
 * \brief Multisample resolve tests for VK_KHR_maintenance10.
 *//*--------------------------------------------------------------------*/

#include "vktPipelineMultisampleResolveMaint10Tests.hpp"
#include "vkImageUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkBarrierUtil.hpp"
#include "vkBufferWithMemory.hpp"

#include "tcuTextureUtil.hpp"
#include "tcuImageCompare.hpp"

#include "deRandom.hpp"

#include <sstream>
#include <cstring>
#include <memory>

namespace vkt
{
namespace pipeline
{

namespace
{

using namespace vk;

using GroupPtr = de::MovePtr<tcu::TestCaseGroup>;

enum class ResolveMethod
{
    CMD = 0,
    RENDER_PASS,
    DYNAMIC_RENDER,
};

enum class ResolveArea
{
    FULL = 0,
    FULL_MULTILAYER,
    FULL_MULTILAYER_REM,        // Same as FULL_MULTILAYER but using VK_REMAINING_ARRAY_LAYERS.
    FULL_MULTILAYER_REM_SINGLE, // Same as FULL_MULTILAYER_REM but only the second layer.
    FULL_3D,                    // Resolve a slice of a 2D layered image to a slice of a 3D image, only applies to CMD.
    REGION,                     // 1 subregion in a single layer, only applies to CMD.
    REGIONS_MULTILAYER,         // 3 subregions in a couple of layers, only applies to CMD.
    REGIONS_MULTILAYER_REM,     // 1 subregion in both layers, only applies to CMD, uses VK_REMAINING_ARRAY_LAYERS.
};

bool isMultiSlice(ResolveArea resolveArea)
{
    return (resolveArea != ResolveArea::FULL && resolveArea != ResolveArea::REGION);
}

enum class SRGBFlags
{
    NONE = 0,
    SKIP,
    ENABLE,
};

struct TestParams
{
    PipelineConstructionType constructionType;
    ResolveMethod resolveMethod;
    VkFormat msFormat;
    VkFormat ssFormat;
    VkImageAspectFlags resolveAspects;
    VkResolveModeFlagBits resolveMode;
    ResolveArea resolveArea;
    SRGBFlags sRGBFlags;

    uint32_t getRandomSeed() const
    {
        return ((msFormat << 24) | (static_cast<uint32_t>(resolveMethod) << 22) | (resolveAspects << 16) |
                (static_cast<uint32_t>(resolveMode) << 12) | (static_cast<uint32_t>(sRGBFlags) << 10));
    }

    // 16x16 with 1 or 2 layers. Z can be the layer count or the 3rd dimension. See below.
    tcu::IVec3 getExtent() const
    {
        tcu::IVec3 baseExtent(16, 16, 1);
        if (isMultiSlice(resolveArea))
            baseExtent.z() = 2;
        return baseExtent;
    }

    bool is3DSingleSample() const
    {
        return (resolveArea == ResolveArea::FULL_3D);
    }

    tcu::IVec3 getMultiSampleExtent() const
    {
        const auto baseExtent = getExtent();
        return tcu::IVec3(baseExtent.x(), baseExtent.y(), 1);
    }

    tcu::IVec3 getSingleSampleExtent() const
    {
        return (is3DSingleSample() ? getExtent() : getMultiSampleExtent());
    }

    uint32_t getMultiSampleLayers() const
    {
        return getExtent().asUint().z();
    }

    uint32_t getSingleSampleLayers() const
    {
        return (is3DSingleSample() ? 1u : getExtent().asUint().z());
    }

    VkSampleCountFlagBits getSampleCount() const
    {
        return VK_SAMPLE_COUNT_4_BIT;
    }

    bool isDepthStencil() const
    {
        return ((resolveAspects & VK_IMAGE_ASPECT_DEPTH_BIT) || (resolveAspects & VK_IMAGE_ASPECT_STENCIL_BIT));
    }

    std::string getGLSLFragOutType() const
    {
        if (isDepthStencil())
            return "";
        if (isUintFormat(msFormat))
            return "uvec4";
        if (isIntFormat(msFormat))
            return "ivec4";
        return "vec4";
    }

    VkImageUsageFlags getImageUsage() const
    {
        VkImageUsageFlags usageFlags = 0u;

        if (isDepthStencil())
            usageFlags |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        else
            usageFlags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

        if (resolveMethod == ResolveMethod::CMD)
            usageFlags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT; // Required by vkCmdResolveImage2.

        return usageFlags;
    }

    VkImageType getMultiSampleImageType() const
    {
        return VK_IMAGE_TYPE_2D;
    }

    VkImageType getSingleSampleImageType() const
    {
        return (is3DSingleSample() ? VK_IMAGE_TYPE_3D : getMultiSampleImageType());
    }

    VkImageCreateInfo getMultiSampleCreateInfo() const
    {
        return VkImageCreateInfo{
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            0u,
            0u, // flags
            getMultiSampleImageType(),
            msFormat,
            makeExtent3D(getMultiSampleExtent()),
            1u,
            getMultiSampleLayers(),
            getSampleCount(),
            VK_IMAGE_TILING_OPTIMAL,
            getImageUsage(),
            VK_SHARING_MODE_EXCLUSIVE,
            0u,
            nullptr,
            VK_IMAGE_LAYOUT_UNDEFINED,
        };
    }

    VkImageViewType getMultiSampleViewType() const
    {
        const auto imageType = getMultiSampleImageType();
        if (imageType == VK_IMAGE_TYPE_3D)
            return VK_IMAGE_VIEW_TYPE_3D;
        const auto layerCount = getMultiSampleLayers();
        return ((layerCount > 1u) ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D);
    }

    VkImageViewType getSingleSampleViewType() const
    {
        const auto imageType = getSingleSampleImageType();
        if (imageType == VK_IMAGE_TYPE_3D)
            return VK_IMAGE_VIEW_TYPE_3D;
        const auto layerCount = getSingleSampleLayers();
        return ((layerCount > 1u) ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D);
    }

    VkImageCreateInfo getSingleSampleCreateInfo() const
    {
        VkImageCreateInfo createInfo = getMultiSampleCreateInfo();

        createInfo.format      = ssFormat;
        createInfo.samples     = VK_SAMPLE_COUNT_1_BIT;
        createInfo.imageType   = getSingleSampleImageType();
        createInfo.extent      = makeExtent3D(getSingleSampleExtent());
        createInfo.arrayLayers = getSingleSampleLayers();

        createInfo.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT; // Always needed for verification.
        if (resolveMethod == ResolveMethod::CMD)
            createInfo.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT; // Needed by vkCmdResolveImage2.

        return createInfo;
    }
};

class Maint10ResolveInstance : public vkt::TestInstance
{
public:
    Maint10ResolveInstance(Context &context, const TestParams &params) : vkt::TestInstance(context), m_params(params)
    {
    }
    ~Maint10ResolveInstance(void) override = default;

    tcu::TestStatus iterate(void) override;

protected:
    const TestParams m_params;
};

class Maint10ResolveCase : public vkt::TestCase
{
public:
    Maint10ResolveCase(tcu::TestContext &testCtx, const std::string &name, const TestParams &params)
        : vkt::TestCase(testCtx, name)
        , m_params(params)
    {
    }
    ~Maint10ResolveCase(void) override = default;

    void checkSupport(Context &context) const override;
    void initPrograms(vk::SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new Maint10ResolveInstance(context, m_params);
    }

protected:
    const TestParams m_params;
};

void Maint10ResolveCase::checkSupport(Context &context) const
{
    const auto ctx = context.getContextCommonData();

    checkPipelineConstructionRequirements(ctx.vki, ctx.physicalDevice, m_params.constructionType);
    context.requireDeviceFunctionality("VK_KHR_maintenance10");
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SAMPLE_RATE_SHADING);

    if (isDepthStencilFormat(m_params.msFormat) && m_params.msFormat != m_params.ssFormat)
    {
        context.requireDeviceFunctionality("VK_KHR_maintenance12");
    }

    if (m_params.resolveMethod == ResolveMethod::CMD)
        context.requireDeviceFunctionality("VK_KHR_copy_commands2");
    else if (m_params.resolveMethod == ResolveMethod::DYNAMIC_RENDER)
        context.requireDeviceFunctionality("VK_KHR_dynamic_rendering");
    else if (m_params.resolveMethod == ResolveMethod::RENDER_PASS)
        context.requireDeviceFunctionality("VK_KHR_create_renderpass2");
    else
        DE_ASSERT(false);

    const auto multiLayer = (m_params.getMultiSampleLayers() > 1u);

    if (multiLayer)
    {
        // Fragment shaders using gl_Layer use OpCapability Geometry in SPIR-V.
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_GEOMETRY_SHADER);

        if (context.getUsedApiVersion() < VK_API_VERSION_1_2)
            TCU_THROW(NotSupportedError, "Vulkan 1.2 required");

        const auto &vk12Features = context.getDeviceVulkan12Features();
        if (!vk12Features.shaderOutputLayer)
            TCU_THROW(NotSupportedError, "shaderOutputLayer not supported");
    }

    const bool resolveDepth   = (m_params.resolveAspects & VK_IMAGE_ASPECT_DEPTH_BIT);
    const bool resolveStencil = (m_params.resolveAspects & VK_IMAGE_ASPECT_STENCIL_BIT);
    const auto tcuFormatSS    = mapVkFormat(m_params.ssFormat);
    const auto tcuFormatMS    = mapVkFormat(m_params.msFormat);

    if (resolveDepth || resolveStencil)
    {
        context.requireDeviceFunctionality("VK_KHR_depth_stencil_resolve");
        const auto &dsResolveProps = context.getDepthStencilResolveProperties();

        if (resolveDepth)
        {
            if ((dsResolveProps.supportedDepthResolveModes & m_params.resolveMode) == 0u)
                TCU_THROW(NotSupportedError, "Required depth resolve mode not supported");
        }

        if (resolveStencil)
        {
            if ((dsResolveProps.supportedStencilResolveModes & m_params.resolveMode) == 0u)
                TCU_THROW(NotSupportedError, "Required stencil resolve mode not supported");

            // When resolveAspects includes stencil, we need to populate a multisample stencil buffer with pseudorandom
            // values. The "regular" method, as used when setting depth, is reading the stencil value from a buffer,
            // using a global sample index, and setting the reference stencil value from the shader, with the stencil
            // test enabled to replace the stencil value with that of the reference. However, some implementations do
            // not support exporting the stencil reference so, instead, we draw one triangle per sample and set the
            // stencil ref dynamically per sample to populate the stencil buffer. As this method is slower (due to the
            // number of state changes, commands and draw calls), we only use it in variants that really need it. They
            // require standard sample locations to work.
            const auto &limits = context.getDeviceProperties().limits;
            if (!limits.standardSampleLocations)
                TCU_THROW(NotSupportedError, "standardSampleLocations not supported");
        }

        if (((tcu::hasDepthComponent(tcuFormatSS.order) || tcu::hasDepthComponent(tcuFormatMS.order)) &&
             !resolveDepth) ||
            ((tcu::hasStencilComponent(tcuFormatSS.order) || tcu::hasStencilComponent(tcuFormatMS.order)) &&
             !resolveStencil))
        {
            if (!dsResolveProps.independentResolveNone)
                TCU_THROW(NotSupportedError, "independentResolveNone not supported");
        }
    }

    if (tcu::isSRGB(tcuFormatSS))
    {
        if (m_params.sRGBFlags != SRGBFlags::NONE)
        {
#ifndef CTS_USES_VULKANSC
            const auto &m10Properties = context.getMaintenance10Properties();
            if (!m10Properties.resolveSrgbFormatSupportsTransferFunctionControl)
                TCU_THROW(NotSupportedError, "resolveSrgbFormatSupportsTransferFunctionControl not supported");
#endif // CTS_USES_VULKANSC
        }
    }

    // Check image format support.
    {
        VkImageFormatProperties formatProps;

        const std::vector<VkImageCreateInfo> createInfos{
            m_params.getMultiSampleCreateInfo(),
            m_params.getSingleSampleCreateInfo(),
        };

        for (const auto &imageInfo : createInfos)
        {
            const auto result = ctx.vki.getPhysicalDeviceImageFormatProperties(
                ctx.physicalDevice, imageInfo.format, imageInfo.imageType, imageInfo.tiling, imageInfo.usage,
                imageInfo.flags, &formatProps);

            if (result == VK_ERROR_FORMAT_NOT_SUPPORTED)
                TCU_THROW(NotSupportedError, "Format not supported");

            VK_CHECK(result);

            if ((formatProps.sampleCounts & imageInfo.samples) == 0u)
                TCU_THROW(NotSupportedError, "Required sample count not supported");
        }
    }
}

// The shaders will basically fill the multisample image with contents from a buffer.
void Maint10ResolveCase::initPrograms(vk::SourceCollections &programCollection) const
{
    const auto layerCount      = m_params.getMultiSampleLayers();
    const bool multiLayer      = (layerCount > 1u);
    const auto glslFragOutType = m_params.getGLSLFragOutType();
    const bool resolveDepth    = (m_params.resolveAspects & VK_IMAGE_ASPECT_DEPTH_BIT);
    const ShaderBuildOptions spv15Options(programCollection.usedVulkanVersion, SPIRV_VERSION_1_5, 0u, false);
    const ShaderBuildOptions defaultOptions;

    std::ostringstream vert;
    vert << "#version 460\n"
         << (multiLayer ? "#extension GL_ARB_shader_viewport_layer_array : require\n" : "")
         << "layout (location=0) in vec4 inPos;\n"
         << "void main (void) {\n"
         << "    gl_Position = inPos;\n"
         << (multiLayer ? "    gl_Layer = gl_InstanceIndex;\n" : "") << "}\n";
    programCollection.glslSources.add("vert")
        << glu::VertexSource(vert.str()) << (multiLayer ? spv15Options : defaultOptions);

    std::ostringstream frag;
    frag << "#version 460\n"
         << (glslFragOutType.empty() ? "" : "layout (location=0) out " + glslFragOutType + " outColor;\n")
         << "struct PixelData {\n"
         << "    " << (glslFragOutType.empty() ? "vec4" : glslFragOutType.c_str()) << " colorValue;\n"
         << "    vec4 dsValue; // .x = depth, .y = stencil (as float)\n"
         << "};\n"
         << "layout (set=0, binding=0) readonly buffer PixelValuesBlock {\n"
         << "    PixelData values[];\n"
         << "} pixels;\n"
         << "layout (push_constant, std430) uniform PushConstantBlock {\n"
         << "    float width;\n"
         << "    float height;\n"
         << "} pc;\n"
         << "void main (void) {\n"
         << "    const uint prevPixels = " << (multiLayer ? "uint(pc.width * pc.height) * uint(gl_Layer)" : "0u")
         << ";\n"
         << "    const uint pixelIndex = uint(floor(gl_FragCoord.y) * pc.width + floor(gl_FragCoord.x)) + prevPixels;\n"
         << "    const uint sampleIndex = pixelIndex * " << m_params.getSampleCount() << " + uint(gl_SampleID);\n"
         << (glslFragOutType.empty() ? "" : "    outColor = pixels.values[sampleIndex].colorValue;\n")
         << (resolveDepth ? "    gl_FragDepth = pixels.values[sampleIndex].dsValue.x;\n" : "") << "}\n";
    programCollection.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

// Resolve regions. This is used in ::iterate().
struct ResolveRegion
{
    VkOffset2D srcOffset;
    VkOffset2D dstOffset;
    VkExtent2D extent;
    uint32_t srcSlice;
    uint32_t dstSlice;
    uint32_t sliceCount;

    ResolveRegion(const VkOffset2D &srcOffset_, const VkOffset2D &dstOffset_, const VkExtent2D &extent_,
                  uint32_t srcSlice_, uint32_t dstSlice_, uint32_t sliceCount_)
        : srcOffset(srcOffset_)
        , dstOffset(dstOffset_)
        , extent(extent_)
        , srcSlice(srcSlice_)
        , dstSlice(dstSlice_)
        , sliceCount(sliceCount_)
    {
    }
};

tcu::Maybe<tcu::UVec3> getSrcRegionCoords(const tcu::UVec3 &coords, const ResolveRegion &region)
{
    if (coords.z() < region.dstSlice ||
        (region.sliceCount != VK_REMAINING_ARRAY_LAYERS && coords.z() >= region.dstSlice + region.sliceCount))
        return tcu::Nothing;

    DE_ASSERT(region.dstOffset.x >= 0);
    DE_ASSERT(region.dstOffset.y >= 0);

    const auto offsetX = static_cast<uint32_t>(region.dstOffset.x);
    const auto offsetY = static_cast<uint32_t>(region.dstOffset.y);

    if (coords.x() < offsetX || coords.x() >= offsetX + region.extent.width)
        return tcu::Nothing;

    if (coords.y() < offsetY || coords.y() >= offsetY + region.extent.height)
        return tcu::Nothing;

    const tcu::IVec2 srcOffset(region.srcOffset.x, region.srcOffset.y);
    const tcu::IVec2 dstOffset(region.dstOffset.x, region.dstOffset.y);
    const tcu::IVec2 diff   = srcOffset - dstOffset;
    const tcu::IVec2 origXY = coords.swizzle(0, 1).asInt();
    const tcu::IVec2 newXY  = origXY + diff;
    const uint32_t newSlice = coords.z() - region.dstSlice + region.srcSlice;

    DE_ASSERT(newXY.x() >= 0);
    DE_ASSERT(newXY.y() >= 0);

    const auto uNewXY = newXY.asUint();
    return tcu::just(tcu::UVec3(uNewXY.x(), uNewXY.y(), newSlice));
}

tcu::Maybe<tcu::UVec3> getFirstSrcRegionCoords(int x, int y, int z, const std::vector<ResolveRegion> &regions)
{
    const tcu::IVec3 iCoords(x, y, z);
    const auto coords = iCoords.asUint();

    for (const auto &region : regions)
    {
        const auto srcCoords = getSrcRegionCoords(coords, region);
        if (static_cast<bool>(srcCoords))
            return srcCoords;
    }

    return tcu::Nothing;
}

// Converts floating point width (total or mantissa) to a threshold.
tcu::Vec4 bitWidthToThreshold(const tcu::IVec4 &bitWidth)
{
    const tcu::Vec4 threshold(bitWidth[0] > 0 ? 1.0f / ((float)(1 << bitWidth[0]) - 1.0f) : 0.0f,
                              bitWidth[1] > 0 ? 1.0f / ((float)(1 << bitWidth[1]) - 1.0f) : 0.0f,
                              bitWidth[2] > 0 ? 1.0f / ((float)(1 << bitWidth[2]) - 1.0f) : 0.0f,
                              bitWidth[3] > 0 ? 1.0f / ((float)(1 << bitWidth[3]) - 1.0f) : 0.0f);
    const tcu::Vec4 factor(1.25f); // Add a small margin to allow for at least 1 LSB difference.
    return threshold * factor;
}

// Only used for UNORM and SFLOAT.
tcu::Vec4 getColorFormatThreshold(VkFormat format)
{
    DE_ASSERT(!isDepthStencilFormat(format));

    const auto tcuFormat    = mapVkFormat(format);
    const auto channelClass = getTextureChannelClass(tcuFormat.type);

    tcu::Vec4 threshold(0.0f);

    if (channelClass == tcu::TEXTURECHANNELCLASS_UNSIGNED_FIXED_POINT)
    {
        const tcu::IVec4 bitWidth(getTextureFormatBitDepth(tcuFormat));
        threshold = bitWidthToThreshold(bitWidth);

        if (isSRGB(tcuFormat))
        {
            // Widen thresholds a bit due to possible low-precision sRGB conversions.
            for (int i = 0; i < decltype(threshold)::SIZE; ++i)
                threshold[i] *= 2.0f;
        }
    }
    else if (channelClass == tcu::TEXTURECHANNELCLASS_FLOATING_POINT)
    {
        const tcu::IVec4 bitWidth(getTextureFormatMantissaBitDepth(tcuFormat));
        threshold = bitWidthToThreshold(bitWidth);
    }
    else
        DE_ASSERT(false);

    return threshold;
}

tcu::TestStatus Maint10ResolveInstance::iterate(void)
{
    const auto ctx          = m_context.getContextCommonData();
    const auto tcuMSFormat  = mapVkFormat(m_params.msFormat);
    const auto tcuSSFormat  = mapVkFormat(m_params.ssFormat);
    const auto msLayerCount = m_params.getMultiSampleLayers();
    const auto ssLayerCount = m_params.getSingleSampleLayers();
    const auto fullExtent   = m_params.getExtent();
    const auto msViewType   = m_params.getMultiSampleViewType();
    const auto ssViewType   = m_params.getSingleSampleViewType();
    const auto bindPoint    = VK_PIPELINE_BIND_POINT_GRAPHICS;
    const auto isSRGB       = tcu::isSRGB(tcuMSFormat);
    const auto is3DSS       = m_params.is3DSingleSample();

    // Create the multisample image.
    const auto msCreateInfo = m_params.getMultiSampleCreateInfo();
    ImageWithMemory msImage(ctx.vkd, ctx.device, ctx.allocator, msCreateInfo, MemoryRequirement::Any);
    const auto msSRR =
        makeImageSubresourceRange(getImageAspectFlags(tcuMSFormat), 0u, 1u, 0u, msCreateInfo.arrayLayers);
    const auto msImageView = makeImageView(ctx.vkd, ctx.device, *msImage, msViewType, m_params.msFormat, msSRR);

    // Create the single sample image, similar to the multi-sample one with a few changes.
    const auto ssCreateInfo = m_params.getSingleSampleCreateInfo();
    ImageWithMemory ssImage(ctx.vkd, ctx.device, ctx.allocator, ssCreateInfo, MemoryRequirement::Any);
    const auto ssSRR =
        makeImageSubresourceRange(getImageAspectFlags(tcuSSFormat), 0u, 1u, 0u, ssCreateInfo.arrayLayers);
    const auto ssImageView = makeImageView(ctx.vkd, ctx.device, *ssImage, ssViewType, m_params.ssFormat, ssSRR);

    // This is equivalent to the frag shaders's PixelData structure.
    struct PixelData
    {
        union
        {
            tcu::Vec4 fColor;
            tcu::IVec4 iColor;
            tcu::UVec4 uColor;
        };
        tcu::Vec4 depthStencil; // .x() is depth, .y() is stencil, as float.

        PixelData()
        {
            memset(reinterpret_cast<void *>(this), 0, sizeof(*this));
        }
    };

    std::vector<ResolveRegion> resolveRegions;
    if (m_params.resolveArea == ResolveArea::FULL || m_params.resolveArea == ResolveArea::FULL_MULTILAYER ||
        m_params.resolveArea == ResolveArea::FULL_MULTILAYER_REM ||
        m_params.resolveArea == ResolveArea::FULL_MULTILAYER_REM_SINGLE || m_params.resolveArea == ResolveArea::FULL_3D)
    {
        const auto srcSlice   = ((m_params.resolveArea == ResolveArea::FULL_MULTILAYER_REM_SINGLE ||
                                m_params.resolveArea == ResolveArea::FULL_3D) ?
                                     1u :
                                     0u);
        const auto dstSlice   = srcSlice;
        const auto sliceCount = ((m_params.resolveArea == ResolveArea::FULL_MULTILAYER_REM ||
                                  m_params.resolveArea == ResolveArea::FULL_MULTILAYER_REM_SINGLE) ?
                                     VK_REMAINING_ARRAY_LAYERS :
                                     ((m_params.resolveArea == ResolveArea::FULL_3D) ? 1u : fullExtent.asUint().z()));

        const auto commonOffset = makeOffset2D(0, 0);
        const auto commonExtent = makeExtent2D(msCreateInfo.extent.width, msCreateInfo.extent.height);
        resolveRegions.push_back(
            ResolveRegion(commonOffset, commonOffset, commonExtent, srcSlice, dstSlice, sliceCount));
    }
    else
    {
        DE_ASSERT(m_params.resolveMethod == ResolveMethod::CMD);
        const auto extent2D        = m_params.getMultiSampleExtent();
        const auto quadrantExtent  = extent2D / tcu::IVec3(2, 2, 1);
        const auto quadrantExtentU = quadrantExtent.asUint();

        if (m_params.resolveArea == ResolveArea::REGION)
        {
            // Resolve the top-left quadrant to the bottom-right quadrant.
            resolveRegions.push_back(ResolveRegion(makeOffset2D(0, 0),
                                                   makeOffset2D(quadrantExtent.x(), quadrantExtent.y()),
                                                   makeExtent2D(quadrantExtentU.x(), quadrantExtentU.y()), 0u, 0u, 1u));
        }
        else if (m_params.resolveArea == ResolveArea::REGIONS_MULTILAYER)
        {
            // Resolve top-left quadrant in the first layer to the bottom-right quadrant in the second layer.
            resolveRegions.push_back(ResolveRegion(makeOffset2D(0, 0),
                                                   makeOffset2D(quadrantExtent.x(), quadrantExtent.y()),
                                                   makeExtent2D(quadrantExtentU.x(), quadrantExtentU.y()), 0u, 1u, 1u));
            // Resolve top-right quadrant in the second layer to the bottom-left quadrant in the first layer.
            resolveRegions.push_back(ResolveRegion(makeOffset2D(quadrantExtent.x(), 0),
                                                   makeOffset2D(0, quadrantExtent.y()),
                                                   makeExtent2D(quadrantExtentU.x(), quadrantExtentU.y()), 1u, 0u, 1u));
            // Resolve bottom-left quadrant in the second layer to the top-left quadrant in the first layer.
            resolveRegions.push_back(ResolveRegion(makeOffset2D(0, quadrantExtent.y()),
                                                   makeOffset2D(quadrantExtent.x(), 0),
                                                   makeExtent2D(quadrantExtentU.x(), quadrantExtentU.y()), 1u, 0u, 1u));
        }
        else if (m_params.resolveArea == ResolveArea::REGIONS_MULTILAYER_REM)
        {
            // Resolve top-left quadrant to the bottom-left quadrant in the second layer.
            resolveRegions.push_back(ResolveRegion(makeOffset2D(0, 0), makeOffset2D(0, quadrantExtent.y()),
                                                   makeExtent2D(quadrantExtentU.x(), quadrantExtentU.y()), 1u, 1u,
                                                   VK_REMAINING_ARRAY_LAYERS));
            // Resolve bottom-left quadrant to the top-left quadrant in the second layer.
            resolveRegions.push_back(ResolveRegion(makeOffset2D(0, quadrantExtent.y()), makeOffset2D(0, 0),
                                                   makeExtent2D(quadrantExtentU.x(), quadrantExtentU.y()), 1u, 1u,
                                                   VK_REMAINING_ARRAY_LAYERS));
            // Resolve top-right quadrant in both layers to the bottom-right quadrant in both layers.
            resolveRegions.push_back(ResolveRegion(
                makeOffset2D(quadrantExtent.x(), 0), makeOffset2D(quadrantExtent.x(), quadrantExtent.y()),
                makeExtent2D(quadrantExtentU.x(), quadrantExtentU.y()), 0u, 0u, VK_REMAINING_ARRAY_LAYERS));
        }
        else
            DE_ASSERT(false);
    }

    // Pixels buffer content.
    const auto randomSeed = m_params.getRandomSeed();
    de::Random rnd(randomSeed);

    const auto sampleCount      = m_params.getSampleCount();
    const auto perPixelSamples  = static_cast<uint32_t>(sampleCount);
    const auto slicePixelCount  = msCreateInfo.extent.width * msCreateInfo.extent.height;
    const auto layerSampleCount = slicePixelCount * perPixelSamples;
    const auto totalSamples     = layerSampleCount * msCreateInfo.arrayLayers;
    std::vector<PixelData> pixelDataVec(totalSamples, PixelData());

    const bool isInt   = isIntFormat(m_params.msFormat);
    const bool isUint  = isUintFormat(m_params.msFormat);
    const bool isFloat = !(isInt || isUint);

    const bool resolveDepth   = (m_params.resolveAspects & VK_IMAGE_ASPECT_DEPTH_BIT);
    const bool resolveStencil = (m_params.resolveAspects & VK_IMAGE_ASPECT_STENCIL_BIT);
    const bool resolveColor   = (m_params.resolveAspects & VK_IMAGE_ASPECT_COLOR_BIT);

    for (const auto &resolveRegion : resolveRegions)
    {
        const uint32_t sliceBegin = resolveRegion.srcSlice;
        const uint32_t sliceEnd   = resolveRegion.srcSlice + ((resolveRegion.sliceCount == VK_REMAINING_ARRAY_LAYERS) ?
                                                                  (msLayerCount - sliceBegin) :
                                                                  resolveRegion.sliceCount);

        for (uint32_t z = sliceBegin; z < sliceEnd; ++z)
        {
            for (uint32_t y = 0u; y < resolveRegion.extent.height; ++y)
            {
                const uint32_t yCoord = y + static_cast<uint32_t>(resolveRegion.srcOffset.y);
                for (uint32_t x = 0u; x < resolveRegion.extent.width; ++x)
                {
                    const uint32_t xCoord = x + static_cast<uint32_t>(resolveRegion.srcOffset.x);
                    for (int s = 0; s < sampleCount; ++s)
                    {
                        const uint32_t pixelIdx = (yCoord * msCreateInfo.extent.width + xCoord) + (slicePixelCount * z);
                        const uint32_t sampleIdx = pixelIdx * sampleCount + s;

                        auto &pixelData = pixelDataVec.at(sampleIdx);

                        if (resolveDepth)
                            pixelData.depthStencil.x() = rnd.getFloat();

                        if (resolveStencil)
                            pixelData.depthStencil.y() = static_cast<float>(rnd.getInt(0, 255));

                        if (resolveColor)
                        {
                            DE_ASSERT(m_params.msFormat == m_params.ssFormat);

                            const auto bitDepth = tcu::getTextureFormatBitDepth(tcuMSFormat);
                            if (isInt)
                            {
                                for (int i = 0; i < 4; ++i)
                                {
                                    if (bitDepth[i] == 0)
                                        ;
                                    else if (bitDepth[i] == 8)
                                        pixelData.iColor[i] = rnd.getInt(-127, 127);
                                    else if (bitDepth[i] == 16)
                                        pixelData.iColor[i] = rnd.getInt(-32767, 32767);
                                    else if (bitDepth[i] == 32)
                                        pixelData.iColor[i] = rnd.getInt(-2147483647, 2147483647);
                                    else
                                        DE_ASSERT(false);
                                }
                            }
                            else if (isUint)
                            {
                                for (int i = 0; i < 4; ++i)
                                {
                                    if (bitDepth[i] == 0)
                                        ;
                                    else if (bitDepth[i] == 8)
                                        pixelData.uColor[i] = rnd.getUint8();
                                    else if (bitDepth[i] == 16)
                                        pixelData.uColor[i] = rnd.getUint16();
                                    else if (bitDepth[i] == 32)
                                        pixelData.uColor[i] = rnd.getUint32();
                                    else
                                        DE_ASSERT(false);
                                }
                            }
                            else if (isFloat)
                            {
                                for (int i = 0; i < 4; ++i)
                                {
                                    if (bitDepth[i] == 0)
                                        ;
                                    else
                                        pixelData.fColor[i] = rnd.getFloat();
                                }
                            }
                            else
                                DE_ASSERT(false);
                        }
                    }
                }
            }
        }
    }

    // Dump the contents into a storage buffer.
    const auto pixelsBufferSize  = static_cast<VkDeviceSize>(de::dataSize(pixelDataVec));
    const auto pixelsBufferUsage = (VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    const auto pixelsBufferInfo  = makeBufferCreateInfo(pixelsBufferSize, pixelsBufferUsage);
    BufferWithMemory pixelsBuffer(ctx.vkd, ctx.device, ctx.allocator, pixelsBufferInfo, HostIntent::W);
    {
        auto &alloc = pixelsBuffer.getAllocation();
        memcpy(alloc.getHostPtr(), de::dataOrNull(pixelDataVec), de::dataSize(pixelDataVec));
        flushAlloc(ctx.vkd, ctx.device, alloc);
    }

    // Verification buffers for color, depth and stencil.
    using BufferWithMemoryPtr = std::unique_ptr<BufferWithMemory>;
    BufferWithMemoryPtr colorVerifBuffer;
    BufferWithMemoryPtr depthVerifBuffer;
    BufferWithMemoryPtr stencilVerifBuffer;

    const auto verifBufferUsage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    uint32_t colorLayerBytes    = 0u;
    uint32_t depthLayerBytes    = 0u;
    uint32_t stencilLayerBytes  = 0u;

    tcu::TextureFormat depthCopyFormat;
    tcu::TextureFormat stencilCopyFormat;

    if (resolveColor)
    {
        const auto pixelBytes = tcu::getPixelSize(tcuSSFormat);
        colorLayerBytes       = slicePixelCount * pixelBytes;
        const auto bufferSize = colorLayerBytes * msLayerCount;

        const auto bufferInfo = makeBufferCreateInfo(bufferSize, verifBufferUsage);
        colorVerifBuffer.reset(new BufferWithMemory(ctx.vkd, ctx.device, ctx.allocator, bufferInfo, HostIntent::R));
    }

    if (resolveDepth)
    {
        depthCopyFormat       = getDepthCopyFormat(m_params.ssFormat);
        const auto pixelBytes = tcu::getPixelSize(depthCopyFormat);
        depthLayerBytes       = slicePixelCount * pixelBytes;
        const auto bufferSize = depthLayerBytes * msLayerCount;

        const auto bufferInfo = makeBufferCreateInfo(bufferSize, verifBufferUsage);
        depthVerifBuffer.reset(new BufferWithMemory(ctx.vkd, ctx.device, ctx.allocator, bufferInfo, HostIntent::R));
    }

    if (resolveStencil)
    {
        stencilCopyFormat     = getStencilCopyFormat(m_params.ssFormat);
        const auto pixelBytes = tcu::getPixelSize(stencilCopyFormat);
        stencilLayerBytes     = slicePixelCount * pixelBytes;
        const auto bufferSize = stencilLayerBytes * msLayerCount;

        const auto bufferInfo = makeBufferCreateInfo(bufferSize, verifBufferUsage);
        stencilVerifBuffer.reset(new BufferWithMemory(ctx.vkd, ctx.device, ctx.allocator, bufferInfo, HostIntent::R));
    }

    // Descriptor set and pipeline layout.
    const auto dataStages = static_cast<VkShaderStageFlags>(VK_SHADER_STAGE_FRAGMENT_BIT);
    const auto descType   = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    DescriptorSetLayoutBuilder setLayoutBuilder;
    setLayoutBuilder.addSingleBinding(descType, dataStages);
    const auto setLayout = setLayoutBuilder.build(ctx.vkd, ctx.device);

    const auto pcSize  = DE_SIZEOF32(tcu::Vec2);
    const auto pcData  = fullExtent.asFloat().swizzle(0, 1);
    const auto pcRange = makePushConstantRange(dataStages, 0u, pcSize);

    PipelineLayoutWrapper pipelineLayout(m_params.constructionType, ctx.vkd, ctx.device, *setLayout, &pcRange);

    // Descriptor pool, set and update.
    DescriptorPoolBuilder descPoolBuilder;
    descPoolBuilder.addType(descType);
    const auto descPool =
        descPoolBuilder.build(ctx.vkd, ctx.device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
    const auto descSet = makeDescriptorSet(ctx.vkd, ctx.device, *descPool, *setLayout);

    DescriptorSetUpdateBuilder setUpdateBuilder;
    const auto descBufferInfo = makeDescriptorBufferInfo(*pixelsBuffer, 0ull, VK_WHOLE_SIZE);
    const auto binding        = DescriptorSetUpdateBuilder::Location::binding;
    setUpdateBuilder.writeSingle(*descSet, binding(0u), descType, &descBufferInfo);
    setUpdateBuilder.update(ctx.vkd, ctx.device);

    // Lets create a vertex buffer with one triangle per sample.
    std::vector<tcu::Vec4> vertices;
    const auto triangleVertices = 3u;
    if (resolveStencil)
    {
        vertices.reserve(totalSamples * triangleVertices);
        const auto floatExtent = fullExtent.asFloat();

        const std::vector<tcu::Vec4> stdSampleOffsets{
            tcu::Vec4(0.375f, 0.125f, 0.0f, 0.0f),
            tcu::Vec4(0.875f, 0.375f, 0.0f, 0.0f),
            tcu::Vec4(0.125f, 0.625f, 0.0f, 0.0f),
            tcu::Vec4(0.625f, 0.875f, 0.0f, 0.0f),
        };
        const float vtxDelta = 0.0625f; // To separate the vertices from the sample center.
        const std::vector<tcu::Vec4> vertexOffsets{
            tcu::Vec4(-vtxDelta, vtxDelta, 0.0f, 0.0f),
            tcu::Vec4(vtxDelta, vtxDelta, 0.0f, 0.0f),
            tcu::Vec4(0.0f, -vtxDelta, 0.0f, 0.0f),
        };
        const tcu::Vec4 xySize(floatExtent.x(), floatExtent.y(), 1.0f, 1.0f);
        const tcu::Vec4 normFbSize(2.0f, 2.0f, 1.0f, 1.0f);
        const tcu::Vec4 normFbOffset(-1.0f, -1.0f, 0.0f, 0.0f);

        for (int y = 0; y < fullExtent.y(); ++y)
            for (int x = 0; x < fullExtent.x(); ++x)
            {
                const tcu::Vec4 baseCoord(static_cast<float>(x), static_cast<float>(y), 0.0f, 1.0f);
                for (int s = 0; s < sampleCount; ++s)
                {
                    const auto sampleCenter = baseCoord + stdSampleOffsets.at(s);
                    for (const auto &vtxOffset : vertexOffsets)
                    {
                        const auto unormCoords = sampleCenter + vtxOffset;
                        const auto normCoords  = unormCoords / xySize * normFbSize + normFbOffset;
                        vertices.push_back(normCoords);
                    }
                }
            }
    }
    else
    {
        vertices.reserve(triangleVertices);
        vertices.emplace_back(-1.0, -1.0, 0.0, 1.0);
        vertices.emplace_back(-1.0, 3.0, 0.0, 1.0);
        vertices.emplace_back(3.0, -1.0, 0.0, 1.0);
    }

    const auto vertexBufferSize  = static_cast<VkDeviceSize>(de::dataSize(vertices));
    const auto vertexBufferUsage = static_cast<VkBufferUsageFlags>(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    const auto vertexBufferInfo  = makeBufferCreateInfo(vertexBufferSize, vertexBufferUsage);
    BufferWithMemory vertexBuffer(ctx.vkd, ctx.device, ctx.allocator, vertexBufferInfo, HostIntent::W);
    {
        auto &alloc = vertexBuffer.getAllocation();
        memcpy(alloc.getHostPtr(), de::dataOrNull(vertices), de::dataSize(vertices));
        flushAlloc(ctx.vkd, ctx.device, alloc);
    }

    // Shaders.
    const auto &binaries = m_context.getBinaryCollection();
    ShaderWrapper vertShader(ctx.vkd, ctx.device, binaries.get("vert"));
    ShaderWrapper fragShader(ctx.vkd, ctx.device, binaries.get("frag"));

    const std::vector<VkViewport> viewports(1u, makeViewport(msCreateInfo.extent));
    const std::vector<VkRect2D> scissors(1u, makeRect2D(msCreateInfo.extent));

    std::vector<VkAttachmentDescription2> attachmentDescriptions;

    const bool isDS   = isDepthStencilFormat(m_params.msFormat);
    const bool ssInRP = (m_params.resolveMethod != ResolveMethod::CMD); // Include single-sample att in render pass.

    // Multisample attachment: if we resolve it with a cmd we need to store results. Otherwise it's resolved in the
    // render pass itself and we do not need to store stuff to the multisample attachment.
    const auto msLoadOp  = VK_ATTACHMENT_LOAD_OP_CLEAR;
    const auto msStoreOp = (ssInRP ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE);
    const auto ssFinalRPLayout =
        (isDS ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

    attachmentDescriptions.push_back(VkAttachmentDescription2{
        VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2,
        nullptr,
        0u,
        m_params.msFormat,
        sampleCount,
        msLoadOp,
        msStoreOp,
        msLoadOp,
        msStoreOp,
        VK_IMAGE_LAYOUT_UNDEFINED,
        ssFinalRPLayout,
    });

    if (ssInRP)
    {
        // Single sample attachment for render pass use.
        const auto ssLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        const auto ssStoreOp = VK_ATTACHMENT_STORE_OP_STORE;

        VkAttachmentDescriptionFlags attFlags = 0u;

#ifndef CTS_USES_VULKANSC
        // Note the render pass wrapper will translate these attachment description flags to
        if (m_params.sRGBFlags == SRGBFlags::ENABLE)
            attFlags |= VK_ATTACHMENT_DESCRIPTION_RESOLVE_ENABLE_TRANSFER_FUNCTION_BIT_KHR;
        else if (m_params.sRGBFlags == SRGBFlags::SKIP)
            attFlags |= VK_ATTACHMENT_DESCRIPTION_RESOLVE_SKIP_TRANSFER_FUNCTION_BIT_KHR;
#endif // CTS_USES_VULKANSC

        attachmentDescriptions.push_back(VkAttachmentDescription2{
            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2,
            nullptr,
            attFlags,
            m_params.ssFormat,
            VK_SAMPLE_COUNT_1_BIT,
            ssLoadOp,
            ssStoreOp,
            ssLoadOp,
            ssStoreOp,
            VK_IMAGE_LAYOUT_UNDEFINED,
            ssFinalRPLayout,
        });
    }

    // Always used.
    const VkAttachmentReference2 msAttRef = {
        VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, 0u, ssFinalRPLayout, msSRR.aspectMask,
    };

    // Only used if ssInRP.
    auto ssAttRef       = msAttRef;
    ssAttRef.attachment = 1u;

    std::vector<VkAttachmentReference2> colorAttRefs;
    std::vector<VkAttachmentReference2> dsAttRefs;

    const auto depthResolveMode   = (resolveDepth ? m_params.resolveMode : VK_RESOLVE_MODE_NONE);
    const auto stencilResolveMode = (resolveStencil ? m_params.resolveMode : VK_RESOLVE_MODE_NONE);

    // Only used if isDS and ssInRP.
    const VkSubpassDescriptionDepthStencilResolve subpassDSResolve = {
        VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE,
        nullptr,
        depthResolveMode,
        stencilResolveMode,
        &ssAttRef,
    };

    // Multisample attachment reference is always used.
    {
        auto &attRefs = (isDS ? dsAttRefs : colorAttRefs);
        attRefs.push_back(msAttRef);
    }

    // Note how resolve attachments are only added here if ssInRP.
    // The DS one when isDS, and the color one otherwise.
    const VkSubpassDescription2 subpassDescription = {
        VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2,
        ((isDS && ssInRP) ? &subpassDSResolve : nullptr), // DS resolve.
        0u,
        bindPoint,
        0u,
        0u,
        nullptr,
        de::sizeU32(colorAttRefs),
        de::dataOrNull(colorAttRefs),
        ((isDS || !ssInRP) ? nullptr : &ssAttRef), // Color resolve.
        de::dataOrNull(dsAttRefs),
        0u,
        nullptr,
    };

    const VkRenderPassCreateInfo2 renderPassCreateInfo = {
        VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2,
        nullptr,
        0u,
        de::sizeU32(attachmentDescriptions),
        de::dataOrNull(attachmentDescriptions),
        1u,
        &subpassDescription,
        0u,
        nullptr,
        0u,
        nullptr,
    };

    const bool isDynamicRendering = (m_params.resolveMethod == ResolveMethod::DYNAMIC_RENDER ||
                                     isConstructionTypeShaderObject(m_params.constructionType));
    RenderPassWrapper renderPass(ctx.vkd, ctx.device, &renderPassCreateInfo, isDynamicRendering);

    {
        std::vector<VkImage> fbImages;
        std::vector<VkImageView> fbViews;

        fbImages.push_back(*msImage);
        fbViews.push_back(*msImageView);

        if (ssInRP)
        {
            fbImages.push_back(*ssImage);
            fbViews.push_back(*ssImageView);
        }

        renderPass.createFramebuffer(ctx.vkd, ctx.device, de::sizeU32(fbImages), de::dataOrNull(fbImages),
                                     de::dataOrNull(fbViews), msCreateInfo.extent.width, msCreateInfo.extent.height,
                                     msCreateInfo.arrayLayers);
    }

    const VkVertexInputBindingDescription vtxBinding{
        0u,
        DE_SIZEOF32(tcu::Vec4),
        VK_VERTEX_INPUT_RATE_VERTEX,
    };

    const VkVertexInputAttributeDescription vtxAttrib{0u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, 0u};

    const VkPipelineVertexInputStateCreateInfo vertexInputStateCreateInfo{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0u, 1u, &vtxBinding, 1u, &vtxAttrib,
    };

    const auto stencilOpState = makeStencilOpState(VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE,
                                                   VK_COMPARE_OP_ALWAYS, 0xFFu, 0xFFu, 0u);
    const VkPipelineDepthStencilStateCreateInfo depthStencilStateCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        nullptr,
        0u,
        makeVkBool(resolveDepth),
        makeVkBool(resolveDepth),
        VK_COMPARE_OP_ALWAYS,
        VK_FALSE,
        makeVkBool(resolveStencil),
        stencilOpState,
        stencilOpState,
        0.0f,
        1.0f,
    };

    const VkPipelineMultisampleStateCreateInfo multisampleStateCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        nullptr,
        0u,
        sampleCount,
        VK_TRUE, // Sample shading enabled. It should be enabled implicitly in any case due to using gl_SampleID.
        1.0f,
        nullptr,
        VK_FALSE,
        VK_FALSE,
    };

    const auto colorWriteMask =
        (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT);

    const VkPipelineColorBlendAttachmentState colorBlendAttachmentState = {
        VK_FALSE,        VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO,
        VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO,
        VK_BLEND_OP_ADD, colorWriteMask,
    };

    const VkPipelineColorBlendStateCreateInfo colorBlendStateCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        nullptr,
        0u,
        VK_FALSE,
        VK_LOGIC_OP_CLEAR,
        (isDS ? 0u : 1u),
        &colorBlendAttachmentState,
        {0.0f, 0.0f, 0.0f, 0.0f},
    };

#ifndef CTS_USES_VULKANSC
    VkPipelineRenderingCreateInfo pipelineRenderingCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        nullptr,
        0u,
        (isDS ? 0u : 1u),
        &m_params.msFormat,
        (resolveDepth ? m_params.msFormat : VK_FORMAT_UNDEFINED),
        (resolveStencil ? m_params.msFormat : VK_FORMAT_UNDEFINED),
    };

    PipelineRenderingCreateInfoWrapper rciWrapper(isDynamicRendering ? &pipelineRenderingCreateInfo : nullptr);
#else
    PipelineRenderingCreateInfoWrapper rciWrapper(nullptr);
#endif

    std::vector<VkDynamicState> dynamicStates;
    if (resolveStencil)
        dynamicStates.push_back(VK_DYNAMIC_STATE_STENCIL_REFERENCE);
    const VkPipelineDynamicStateCreateInfo dynamicStateCreateInfo{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        nullptr,
        0u,
        de::sizeU32(dynamicStates),
        de::dataOrNull(dynamicStates),
    };

    GraphicsPipelineWrapper pipeline(ctx.vki, ctx.vkd, ctx.physicalDevice, ctx.device, m_context.getDeviceExtensions(),
                                     m_params.constructionType);
    pipeline.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
        .setDefaultRasterizationState()
        .setDynamicState(&dynamicStateCreateInfo)
        .setupVertexInputState(&vertexInputStateCreateInfo)
        .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, renderPass.get(), 0u, vertShader,
                                          nullptr, ShaderWrapper(), ShaderWrapper(), ShaderWrapper(), nullptr, nullptr,
                                          rciWrapper)
        .setupFragmentShaderState(pipelineLayout, renderPass.get(), 0u, fragShader, &depthStencilStateCreateInfo,
                                  &multisampleStateCreateInfo)
        .setupFragmentOutputState(renderPass.get(), 0u, &colorBlendStateCreateInfo, &multisampleStateCreateInfo)
        .buildPipeline();

    CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer   = *cmd.cmdBuffer;
    VkImageLayout ssLayout = VK_IMAGE_LAYOUT_UNDEFINED; // Track the single-sample image layout.

    beginCommandBuffer(ctx.vkd, cmdBuffer);
    renderPass.begin(ctx.vkd, cmdBuffer, scissors.at(0u), tcu::Vec4(0.0f));
    ctx.vkd.cmdBindDescriptorSets(cmdBuffer, bindPoint, *pipelineLayout, 0u, 1u, &descSet.get(), 0u, nullptr);
    ctx.vkd.cmdPushConstants(cmdBuffer, *pipelineLayout, dataStages, 0u, pcSize, &pcData);
    const VkDeviceSize vertexBufferOffset = 0ull;
    ctx.vkd.cmdBindVertexBuffers(cmdBuffer, 0u, 1u, &vertexBuffer.get(), &vertexBufferOffset);
    pipeline.bind(cmdBuffer);
    if (resolveStencil)
    {
        for (uint32_t z = 0; z < msCreateInfo.arrayLayers; ++z)
            for (int y = 0; y < fullExtent.y(); ++y)
                for (int x = 0; x < fullExtent.x(); ++x)
                    for (int s = 0; s < sampleCount; ++s)
                    {
                        if (resolveStencil)
                        {
                            const auto prevPixels  = z * fullExtent.x() * fullExtent.y();
                            const auto pixelIndex  = y * fullExtent.x() + x + prevPixels;
                            const auto sampleIndex = pixelIndex * sampleCount + s;
                            const auto stencilValue =
                                static_cast<uint32_t>(pixelDataVec.at(sampleIndex).depthStencil.y());
                            ctx.vkd.cmdSetStencilReference(cmdBuffer, VK_STENCIL_FACE_FRONT_AND_BACK, stencilValue);
                        }
                        const auto firstVertex =
                            static_cast<uint32_t>((y * fullExtent.x() + x) * sampleCount + s) * triangleVertices;
                        ctx.vkd.cmdDraw(cmdBuffer, triangleVertices, 1u, firstVertex, z);
                    }
    }
    else
    {
        ctx.vkd.cmdDraw(cmdBuffer, de::sizeU32(vertices), msCreateInfo.arrayLayers, 0u, 0u);
    }
    renderPass.end(ctx.vkd, cmdBuffer);

    if (m_params.resolveMethod == ResolveMethod::CMD)
    {
        // Clear single-sample image and move it to the right layout.
        {
            // Move single-sample image to the right layout for clearing.
            {
                const auto barrier = makeImageMemoryBarrier(0u, VK_ACCESS_TRANSFER_WRITE_BIT, ssLayout,
                                                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, *ssImage, ssSRR);
                cmdPipelineImageMemoryBarrier(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                              VK_PIPELINE_STAGE_TRANSFER_BIT, &barrier);
            }
            ssLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

            if (isDS)
            {
                VkClearDepthStencilValue clearValue;
                memset(&clearValue, 0, sizeof(clearValue));
                ctx.vkd.cmdClearDepthStencilImage(cmdBuffer, *ssImage, ssLayout, &clearValue, 1u, &ssSRR);
            }
            else
            {
                VkClearColorValue clearValue;
                memset(&clearValue, 0, sizeof(clearValue));
                ctx.vkd.cmdClearColorImage(cmdBuffer, *ssImage, ssLayout, &clearValue, 1u, &ssSRR);
            }

            // Sync single-sample clears with the resolve command.
            {
                const auto barrier = makeImageMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                                                            ssLayout, ssLayout, *ssImage, ssSRR);
                cmdPipelineImageMemoryBarrier(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                              VK_PIPELINE_STAGE_TRANSFER_BIT, &barrier);
            }
        }

        // Sync attachment writes with transfer reads in the multi-sample image.
        {
            const auto srcAccess =
                (isDS ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
            const auto srcStages =
                (isDS ? (VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT) :
                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
            const auto barrier = makeImageMemoryBarrier(srcAccess, VK_ACCESS_TRANSFER_READ_BIT, ssFinalRPLayout,
                                                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *msImage, msSRR);
            cmdPipelineImageMemoryBarrier(ctx.vkd, cmdBuffer, srcStages, VK_PIPELINE_STAGE_TRANSFER_BIT, &barrier);
        }

        // Resolve the selected regions.
        {
            // Convert the resolve regions info we created above to the expected structures.
            std::vector<VkImageResolve2> imageResolveRegions;
            imageResolveRegions.reserve(resolveRegions.size());

            for (const auto &region : resolveRegions)
            {
                if (is3DSS)
                    DE_ASSERT(region.sliceCount == 1u);

                const auto msResolveBaseLayer  = region.srcSlice;
                const auto msResolveLayerCount = region.sliceCount;

                const VkImageSubresourceLayers msLayer = {
                    m_params.resolveAspects,
                    0u,
                    msResolveBaseLayer,
                    msResolveLayerCount,
                };

                const auto msOffset = makeOffset3D(region.srcOffset.x, region.srcOffset.y, 0);

                const auto ssResolveBaseLayer  = (is3DSS ? 0u : region.dstSlice);
                const auto ssResolveLayerCount = (is3DSS ? 1u : region.sliceCount);

                const VkImageSubresourceLayers ssLayer = {
                    m_params.resolveAspects,
                    0u,
                    ssResolveBaseLayer,
                    ssResolveLayerCount,
                };

                const auto ssZOffset = (is3DSS ? static_cast<int32_t>(region.dstSlice) : 0);
                const auto ssOffset  = makeOffset3D(region.dstOffset.x, region.dstOffset.y, ssZOffset);

                // Extent is common for both, and specifies a single slice.
                const auto extent = makeExtent3D(region.extent.width, region.extent.height, 1u);

                imageResolveRegions.push_back(VkImageResolve2{
                    VK_STRUCTURE_TYPE_IMAGE_RESOLVE_2,
                    nullptr,
                    msLayer,
                    msOffset,
                    ssLayer,
                    ssOffset,
                    extent,
                });
            }

#ifndef CTS_USES_VULKANSC
            VkResolveImageFlagsKHR resolveModeFlags = 0u;

            if (m_params.sRGBFlags == SRGBFlags::ENABLE)
                resolveModeFlags |= VK_RESOLVE_IMAGE_ENABLE_TRANSFER_FUNCTION_BIT_KHR;
            else if (m_params.sRGBFlags == SRGBFlags::SKIP)
                resolveModeFlags |= VK_RESOLVE_IMAGE_SKIP_TRANSFER_FUNCTION_BIT_KHR;

            const VkResolveImageModeInfoKHR resolveModeInfo = {
                VK_STRUCTURE_TYPE_RESOLVE_IMAGE_MODE_INFO_KHR,
                nullptr,
                resolveModeFlags,
                (isDS ? depthResolveMode : m_params.resolveMode),
                (isDS ? stencilResolveMode : VK_RESOLVE_MODE_NONE),
            };
#endif // CTS_USES_VULKANSC

            const VkResolveImageInfo2 resolveImageInfo = {
                VK_STRUCTURE_TYPE_RESOLVE_IMAGE_INFO_2,
#ifndef CTS_USES_VULKANSC
                &resolveModeInfo,
#else
                nullptr,
#endif // CTS_USES_VULKANSC
                *msImage,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                *ssImage,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                de::sizeU32(imageResolveRegions),
                de::dataOrNull(imageResolveRegions),
            };

#ifndef CTS_USES_VULKANSC
            ctx.vkd.cmdResolveImage2(cmdBuffer, &resolveImageInfo);
#else
            ctx.vkd.cmdResolveImage2KHR(cmdBuffer, &resolveImageInfo);
#endif // CTS_USES_VULKANSC
        }
    }
    else
        ssLayout = ssFinalRPLayout;

    // Copy single-sample image to verification buffer(s).
    {
        // Note the color access flags also apply to DS resolves as per the spec.
        const auto srcAccess =
            ((ssLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) ? VK_ACCESS_TRANSFER_WRITE_BIT :
                                                                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
        const auto srcStage =
            ((ssLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) ? VK_PIPELINE_STAGE_TRANSFER_BIT :
                                                                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
        const auto dstAccess = VK_ACCESS_TRANSFER_READ_BIT;
        const auto dstStage  = VK_PIPELINE_STAGE_TRANSFER_BIT;

        const auto barrier = makeImageMemoryBarrier(srcAccess, dstAccess, ssLayout,
                                                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *ssImage, ssSRR);
        cmdPipelineImageMemoryBarrier(ctx.vkd, cmdBuffer, srcStage, dstStage, &barrier);
        ssLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

        if (resolveColor)
        {
            const auto srLayers   = makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, ssLayerCount);
            const auto copyRegion = makeBufferImageCopy(ssCreateInfo.extent, srLayers);
            ctx.vkd.cmdCopyImageToBuffer(cmdBuffer, *ssImage, ssLayout, colorVerifBuffer->get(), 1u, &copyRegion);
        }

        if (resolveDepth)
        {
            const auto srLayers   = makeImageSubresourceLayers(VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 0u, ssLayerCount);
            const auto copyRegion = makeBufferImageCopy(ssCreateInfo.extent, srLayers);
            ctx.vkd.cmdCopyImageToBuffer(cmdBuffer, *ssImage, ssLayout, depthVerifBuffer->get(), 1u, &copyRegion);
        }

        if (resolveStencil)
        {
            const auto srLayers   = makeImageSubresourceLayers(VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 0u, ssLayerCount);
            const auto copyRegion = makeBufferImageCopy(ssCreateInfo.extent, srLayers);
            ctx.vkd.cmdCopyImageToBuffer(cmdBuffer, *ssImage, ssLayout, stencilVerifBuffer->get(), 1u, &copyRegion);
        }
    }

    // Sync host reads.
    {
        const auto barrier = makeMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
        cmdPipelineMemoryBarrier(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                                 &barrier);
    }

    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    using ConstPixelBufferAccessPtr = std::unique_ptr<tcu::ConstPixelBufferAccess>;
    ConstPixelBufferAccessPtr colorResult;
    ConstPixelBufferAccessPtr depthResult;
    ConstPixelBufferAccessPtr stencilResult;

    if (colorVerifBuffer)
    {
        auto &alloc = colorVerifBuffer->getAllocation();
        invalidateAlloc(ctx.vkd, ctx.device, alloc);
        colorResult.reset(new tcu::ConstPixelBufferAccess(tcuSSFormat, fullExtent, alloc.getHostPtr()));
    }

    if (depthVerifBuffer)
    {
        auto &alloc = depthVerifBuffer->getAllocation();
        invalidateAlloc(ctx.vkd, ctx.device, alloc);
        depthResult.reset(new tcu::ConstPixelBufferAccess(depthCopyFormat, fullExtent, alloc.getHostPtr()));
    }

    if (stencilVerifBuffer)
    {
        auto &alloc = stencilVerifBuffer->getAllocation();
        invalidateAlloc(ctx.vkd, ctx.device, alloc);
        stencilResult.reset(new tcu::ConstPixelBufferAccess(stencilCopyFormat, fullExtent, alloc.getHostPtr()));
    }

    // Prepare expected outputs.
    using TextureLevelPtr = std::unique_ptr<tcu::TextureLevel>;
    TextureLevelPtr colorRefLevel;
    TextureLevelPtr depthRefLevel;
    TextureLevelPtr stencilRefLevel;

    // Get index for pixelDataVec given the x,y,z and the sample id.
    const auto getSampleIndex = [&](int x, int y, int z, uint32_t s)
    {
        const auto pixelInLayer = (y * fullExtent.x() + x);
        const auto pixelIdx     = z * fullExtent.x() * fullExtent.y() + pixelInLayer;
        const auto sampleIdx    = static_cast<uint32_t>(pixelIdx) * perPixelSamples + s;
        return sampleIdx;
    };

    // When dividing to calculate an average, use these.
    const float sampleCountDiv = static_cast<float>(perPixelSamples);
    const tcu::Vec4 vectorDiv(sampleCountDiv);

#ifndef CTS_USES_VULKANSC
    const auto &m10Properties         = m_context.getMaintenance10Properties();
    const bool averageInLinearDefault = m10Properties.resolveSrgbFormatAppliesTransferFunction;
#else
    const bool averageInLinearDefault = true;
#endif // CTS_USES_VULKANSC

    if (resolveColor)
    {
        colorRefLevel.reset(new tcu::TextureLevel(tcuSSFormat, fullExtent.x(), fullExtent.y(), fullExtent.z()));
        tcu::PixelBufferAccess colorReference = colorRefLevel->getAccess();
        tcu::clear(colorReference, tcu::Vec4(0.0f));

        for (int z = 0; z < fullExtent.z(); ++z)
            for (int y = 0; y < fullExtent.y(); ++y)
                for (int x = 0; x < fullExtent.x(); ++x)
                {
                    const auto srcCoords = getFirstSrcRegionCoords(x, y, z, resolveRegions);
                    if (!srcCoords)
                        continue;

                    // Gather color samples.
                    std::vector<const PixelData *> samples;
                    samples.reserve(perPixelSamples);

                    for (uint32_t s = 0; s < perPixelSamples; ++s)
                        samples.push_back(
                            &pixelDataVec.at(getSampleIndex(srcCoords->x(), srcCoords->y(), srcCoords->z(), s)));

                    if (isInt)
                    {
                        if (m_params.resolveMode == VK_RESOLVE_MODE_SAMPLE_ZERO_BIT)
                            colorReference.setPixel(samples.front()->iColor, x, y, z);
                        else
                            DE_ASSERT(false);
                    }
                    else if (isUint)
                    {
                        if (m_params.resolveMode == VK_RESOLVE_MODE_SAMPLE_ZERO_BIT)
                            colorReference.setPixel(samples.front()->uColor, x, y, z);
                        else
                            DE_ASSERT(false);
                    }
                    else if (isFloat)
                    {
                        if (m_params.resolveMode == VK_RESOLVE_MODE_AVERAGE_BIT)
                        {
                            bool averageInNonLinear = false;
                            if (isSRGB)
                                averageInNonLinear =
                                    (m_params.sRGBFlags == SRGBFlags::SKIP ||
                                     (m_params.sRGBFlags == SRGBFlags::NONE && !averageInLinearDefault));

                            tcu::Vec4 average(0.0f);
                            for (const auto &sample : samples)
                                average += (averageInNonLinear ? tcu::linearToSRGB(sample->fColor) : sample->fColor);
                            average = average / vectorDiv;

                            // setPixel does not transform anything for sRGB formats, so we need to make sure values
                            // are in non-linear space before saving them.
                            if (isSRGB && !averageInNonLinear)
                                average = tcu::linearToSRGB(average);

                            colorReference.setPixel(average, x, y, z);
                        }
                        else
                            DE_ASSERT(false);
                    }
                    else
                        DE_ASSERT(false);
                }
    }

    if (resolveDepth)
    {
        depthRefLevel.reset(new tcu::TextureLevel(depthCopyFormat, fullExtent.x(), fullExtent.y(), fullExtent.z()));
        tcu::PixelBufferAccess depthReference = depthRefLevel->getAccess();
        tcu::clearDepth(depthReference, 0.0f);

        for (int z = 0; z < fullExtent.z(); ++z)
            for (int y = 0; y < fullExtent.y(); ++y)
                for (int x = 0; x < fullExtent.x(); ++x)
                {
                    const auto srcCoords = getFirstSrcRegionCoords(x, y, z, resolveRegions);
                    if (!srcCoords)
                        continue;

                    // Gather color samples.
                    std::vector<const PixelData *> samples;
                    samples.reserve(perPixelSamples);

                    for (uint32_t s = 0; s < perPixelSamples; ++s)
                        samples.push_back(
                            &pixelDataVec.at(getSampleIndex(srcCoords->x(), srcCoords->y(), srcCoords->z(), s)));

                    if (m_params.resolveMode == VK_RESOLVE_MODE_SAMPLE_ZERO_BIT)
                        depthReference.setPixDepth(samples.front()->depthStencil.x(), x, y, z);
                    else if (m_params.resolveMode == VK_RESOLVE_MODE_MIN_BIT)
                    {
                        float minDepth = 1000.0f; // Large value that will be overwritten.
                        for (const auto &sample : samples)
                        {
                            if (sample->depthStencil.x() < minDepth)
                                minDepth = sample->depthStencil.x();
                        }
                        depthReference.setPixDepth(minDepth, x, y, z);
                    }
                    else if (m_params.resolveMode == VK_RESOLVE_MODE_MAX_BIT)
                    {
                        float maxDepth = -1000.0f; // Small value that will be overwritten.
                        for (const auto &sample : samples)
                        {
                            if (sample->depthStencil.x() > maxDepth)
                                maxDepth = sample->depthStencil.x();
                        }
                        depthReference.setPixDepth(maxDepth, x, y, z);
                    }
                    else if (m_params.resolveMode == VK_RESOLVE_MODE_AVERAGE_BIT)
                    {
                        float avg = 0.0f;
                        for (const auto &sample : samples)
                            avg += sample->depthStencil.x();
                        avg /= sampleCountDiv;
                        depthReference.setPixDepth(avg, x, y, z);
                    }
                    else
                        DE_ASSERT(false);
                }
    }

    if (resolveStencil)
    {
        stencilRefLevel.reset(new tcu::TextureLevel(stencilCopyFormat, fullExtent.x(), fullExtent.y(), fullExtent.z()));
        tcu::PixelBufferAccess stencilReference = stencilRefLevel->getAccess();
        tcu::clearStencil(stencilReference, 0);

        for (int z = 0; z < fullExtent.z(); ++z)
            for (int y = 0; y < fullExtent.y(); ++y)
                for (int x = 0; x < fullExtent.x(); ++x)
                {
                    const auto srcCoords = getFirstSrcRegionCoords(x, y, z, resolveRegions);
                    if (!srcCoords)
                        continue;

                    // Gather color samples.
                    std::vector<const PixelData *> samples;
                    samples.reserve(perPixelSamples);

                    for (uint32_t s = 0; s < perPixelSamples; ++s)
                        samples.push_back(
                            &pixelDataVec.at(getSampleIndex(srcCoords->x(), srcCoords->y(), srcCoords->z(), s)));

                    if (m_params.resolveMode == VK_RESOLVE_MODE_SAMPLE_ZERO_BIT)
                        stencilReference.setPixStencil(static_cast<int>(samples.front()->depthStencil.y()), x, y, z);
                    else if (m_params.resolveMode == VK_RESOLVE_MODE_MIN_BIT)
                    {
                        int minStencil = std::numeric_limits<int>::max(); // Large value that will be overwritten.
                        for (const auto &sample : samples)
                        {
                            const int stencilVal = static_cast<int>(sample->depthStencil.y());
                            if (stencilVal < minStencil)
                                minStencil = stencilVal;
                        }
                        stencilReference.setPixStencil(minStencil, x, y, z);
                    }
                    else if (m_params.resolveMode == VK_RESOLVE_MODE_MAX_BIT)
                    {
                        int maxStencil = std::numeric_limits<int>::min(); // Small value that will be overwritten.
                        for (const auto &sample : samples)
                        {
                            const int stencilVal = static_cast<int>(sample->depthStencil.y());
                            if (stencilVal > maxStencil)
                                maxStencil = stencilVal;
                        }
                        stencilReference.setPixStencil(maxStencil, x, y, z);
                    }
                    else
                        DE_ASSERT(false);
                }
    }

    bool pass = true;
    auto &log = m_context.getTestContext().getLog();

    if (resolveColor)
    {
        tcu::ConstPixelBufferAccess colorReference = colorRefLevel->getAccess();
        for (uint32_t i = 0u; i < msLayerCount; ++i)
        {
            const auto refLayer =
                tcu::getSubregion(colorReference, 0, 0, static_cast<int>(i), fullExtent.x(), fullExtent.y(), 1);
            const auto resLayer =
                tcu::getSubregion(*colorResult, 0, 0, static_cast<int>(i), fullExtent.x(), fullExtent.y(), 1);

            const std::string setName = "Color-Layer" + std::to_string(i);
            if (isInt || isUint)
            {
                const tcu::UVec4 threshold(0u); // Expect exact results for these resolves.
                if (!tcu::intThresholdCompare(log, setName.c_str(), "", refLayer, resLayer, threshold,
                                              tcu::COMPARE_LOG_ON_ERROR))
                    pass = false;
            }
            else
            {
                const auto threshold = getColorFormatThreshold(m_params.ssFormat);
                if (!tcu::floatThresholdCompare(log, setName.c_str(), "", refLayer, resLayer, threshold,
                                                tcu::COMPARE_LOG_ON_ERROR))
                    pass = false;
            }
        }
    }

    if (resolveDepth)
    {
        tcu::ConstPixelBufferAccess depthReference = depthRefLevel->getAccess();
        for (uint32_t i = 0u; i < msLayerCount; ++i)
        {
            const auto refLayer =
                tcu::getSubregion(depthReference, 0, 0, static_cast<int>(i), fullExtent.x(), fullExtent.y(), 1);
            const auto resLayer =
                tcu::getSubregion(*depthResult, 0, 0, static_cast<int>(i), fullExtent.x(), fullExtent.y(), 1);

            // Choose a threshold according to the format. The threshold will generally be more than 1 unit but less
            // than 2 for UNORM formats. For SFLOAT, which has 24 mantissa bits (23 explicitly stored), we make it
            // similar to D24.
            float depthThreshold = 0.0f;
            switch (m_params.ssFormat)
            {
            case VK_FORMAT_D16_UNORM:
            case VK_FORMAT_D16_UNORM_S8_UINT:
                depthThreshold = 0.000025f;
                break;
            case VK_FORMAT_D24_UNORM_S8_UINT:
            case VK_FORMAT_D32_SFLOAT:
            case VK_FORMAT_D32_SFLOAT_S8_UINT:
                // In practice, we detected that the original threshold here (0.000000075f) was not enough in some
                // cases. We need to take into account that the reference value is calculated using floats, which have
                // their own precission issues, and the spec does not specify how the implementation calculates the
                // average. If the implementation is storing the sample values first as D24s and sampling them later,
                // it's losing precission already in that step, on top of the average and final store.
                //
                // Increasing the threshold to 2 units for D24 and D32 is still reasonable.
                //
                //depthThreshold = 0.000000075f;
                depthThreshold = 0.000000125f;
                break;
            default:
                DE_ASSERT(false);
                break;
            }

            const std::string setName = "Depth-Layer" + std::to_string(i);
            if (!tcu::dsThresholdCompare(log, setName.c_str(), "", refLayer, resLayer, depthThreshold,
                                         tcu::COMPARE_LOG_ON_ERROR))
                pass = false;
        }
    }

    if (resolveStencil)
    {
        tcu::ConstPixelBufferAccess stencilReference = stencilRefLevel->getAccess();
        for (uint32_t i = 0u; i < msLayerCount; ++i)
        {
            const auto refLayer =
                tcu::getSubregion(stencilReference, 0, 0, static_cast<int>(i), fullExtent.x(), fullExtent.y(), 1);
            const auto resLayer =
                tcu::getSubregion(*stencilResult, 0, 0, static_cast<int>(i), fullExtent.x(), fullExtent.y(), 1);

            // Expect exact results for these resolves.
            const std::string setName = "Stencil-Layer" + std::to_string(i);
            if (!tcu::dsThresholdCompare(log, setName.c_str(), "", refLayer, resLayer, 0.0f, tcu::COMPARE_LOG_ON_ERROR))
                pass = false;
        }
    }

    if (!pass)
        TCU_FAIL("Unexpected results found in some buffers; check log for details --");

    return tcu::TestStatus::pass("Pass");
}

} // namespace

tcu::TestCaseGroup *createMultisampleResolveMaint10Tests(tcu::TestContext &testCtx,
                                                         PipelineConstructionType pipelineConstructionType)
{
    const struct
    {
        ResolveMethod resolveMethod;
        const char *name;
    } resolveMethods[] = {
        {ResolveMethod::CMD, "resolve_cmd"},
        {ResolveMethod::RENDER_PASS, "render_pass_resolve"},
        {ResolveMethod::DYNAMIC_RENDER, "dynamic_render_resolve"},
    };

    // Test a mix of formats with varying bit widths, numeric types and total size.
    const std::vector<VkFormat> colorFormats{
        VK_FORMAT_R8_UNORM,
        VK_FORMAT_R8_UINT,
        VK_FORMAT_R8_SINT,
        VK_FORMAT_R8_SRGB,
        VK_FORMAT_R8G8_UNORM,
        VK_FORMAT_R8G8_UINT,
        VK_FORMAT_R8G8_SINT,
        VK_FORMAT_R8G8_SRGB,
        VK_FORMAT_R8G8B8_UNORM,
        VK_FORMAT_R8G8B8_UINT,
        VK_FORMAT_R8G8B8_SINT,
        VK_FORMAT_R8G8B8_SRGB,
        VK_FORMAT_B8G8R8_UNORM,
        VK_FORMAT_B8G8R8_UINT,
        VK_FORMAT_B8G8R8_SINT,
        VK_FORMAT_B8G8R8_SRGB,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_FORMAT_R8G8B8A8_UINT,
        VK_FORMAT_R8G8B8A8_SINT,
        VK_FORMAT_R8G8B8A8_SRGB,
        VK_FORMAT_B8G8R8A8_UNORM,
        VK_FORMAT_B8G8R8A8_UINT,
        VK_FORMAT_B8G8R8A8_SINT,
        VK_FORMAT_B8G8R8A8_SRGB,
        VK_FORMAT_A8B8G8R8_UNORM_PACK32,
        VK_FORMAT_A8B8G8R8_UINT_PACK32,
        VK_FORMAT_A8B8G8R8_SINT_PACK32,
        VK_FORMAT_A8B8G8R8_SRGB_PACK32,
        //VK_FORMAT_A2R10G10B10_UNORM_PACK32,
        //VK_FORMAT_A2R10G10B10_UINT_PACK32,
        //VK_FORMAT_A2R10G10B10_SINT_PACK32,
        //VK_FORMAT_A2B10G10R10_UNORM_PACK32,
        VK_FORMAT_R16_UNORM,
        VK_FORMAT_R16_UINT,
        VK_FORMAT_R16_SINT,
        VK_FORMAT_R16_SFLOAT,
        VK_FORMAT_R16G16_UNORM,
        VK_FORMAT_R16G16_UINT,
        VK_FORMAT_R16G16_SINT,
        VK_FORMAT_R16G16_SFLOAT,
        VK_FORMAT_R16G16B16_UNORM,
        VK_FORMAT_R16G16B16_UINT,
        VK_FORMAT_R16G16B16_SINT,
        VK_FORMAT_R16G16B16A16_UNORM,
        VK_FORMAT_R16G16B16A16_UINT,
        VK_FORMAT_R16G16B16A16_SINT,
        VK_FORMAT_R16G16B16A16_SFLOAT,
        VK_FORMAT_R32_UINT,
        VK_FORMAT_R32_SINT,
        VK_FORMAT_R32_SFLOAT,
        VK_FORMAT_R32G32B32A32_UINT,
        VK_FORMAT_R32G32B32A32_SINT,
        VK_FORMAT_R32G32B32A32_SFLOAT,
    };

    const std::vector<VkFormat> dsFormats{
        VK_FORMAT_D16_UNORM,         VK_FORMAT_D32_SFLOAT,        VK_FORMAT_S8_UINT,
        VK_FORMAT_D16_UNORM_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT,
    };

    std::vector<VkFormat> formatList;
    formatList.reserve(colorFormats.size() + dsFormats.size());
    formatList.insert(formatList.end(), colorFormats.begin(), colorFormats.end());
    formatList.insert(formatList.end(), dsFormats.begin(), dsFormats.end());

    const struct
    {
        VkImageAspectFlags resolveAspects;
        const char *name;
    } resolveAspectsCases[] = {
        {VK_IMAGE_ASPECT_COLOR_BIT, "color"},
        {VK_IMAGE_ASPECT_DEPTH_BIT, "depth"},
        {VK_IMAGE_ASPECT_STENCIL_BIT, "stencil"},
        {(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT), "depth_stencil"},
    };

    const struct
    {
        VkResolveModeFlagBits resolveMode;
        const char *name;
    } resolveModeCases[] = {
        {VK_RESOLVE_MODE_AVERAGE_BIT, "average"},
        {VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, "sample_zero"},
        {VK_RESOLVE_MODE_MIN_BIT, "min"},
        {VK_RESOLVE_MODE_MAX_BIT, "max"},
    };

    const struct
    {
        ResolveArea resolveArea;
        const char *name;
    } resolveAreaCases[] = {
        {ResolveArea::FULL, "full"},
        {ResolveArea::FULL_MULTILAYER, "full_multilayer"},
        {ResolveArea::FULL_MULTILAYER_REM, "full_multilayer_rem"},
        {ResolveArea::FULL_MULTILAYER_REM_SINGLE, "full_multilayer_rem_single"},
        {ResolveArea::FULL_3D, "full_3d"},
        {ResolveArea::REGION, "region"},
        {ResolveArea::REGIONS_MULTILAYER, "regions_multilayer"},
        {ResolveArea::REGIONS_MULTILAYER_REM, "regions_multilayer_rem"},
    };

    const struct
    {
        SRGBFlags sRGBFlags;
        const char *name;
    } srgbFlagsCases[] = {
        {SRGBFlags::NONE, "no_flags"},
        {SRGBFlags::ENABLE, "enable_transfer"},
        {SRGBFlags::SKIP, "skip_transfer"},
    };

    GroupPtr mainGroup(new tcu::TestCaseGroup(testCtx, "m10_resolve"));

    for (const auto &resolveMethodCase : resolveMethods)
    {
        // When using shader objects, we cannot resolve using render passes.
        if (isConstructionTypeShaderObject(pipelineConstructionType) &&
            resolveMethodCase.resolveMethod == ResolveMethod::RENDER_PASS)
            continue;

        GroupPtr methodGrp(new tcu::TestCaseGroup(testCtx, resolveMethodCase.name));

        for (const auto &format : formatList)
        {
            const auto tcuFormat  = mapVkFormat(format);
            const auto formatName = getFormatSimpleName(format);
            const bool isSRGB     = isSrgbFormat(format);

            // For dynamic rendering and render passes we're only interested in testing the new flags, so we will only use sRGB formats.
            if ((resolveMethodCase.resolveMethod == ResolveMethod::DYNAMIC_RENDER ||
                 resolveMethodCase.resolveMethod == ResolveMethod::RENDER_PASS) &&
                !isSRGB)
                continue;

            GroupPtr formatGrp(new tcu::TestCaseGroup(testCtx, formatName.c_str()));

            for (const auto &resolveAspects : resolveAspectsCases)
            {
                const bool resolveColor   = (resolveAspects.resolveAspects & VK_IMAGE_ASPECT_COLOR_BIT);
                const bool resolveDepth   = (resolveAspects.resolveAspects & VK_IMAGE_ASPECT_DEPTH_BIT);
                const bool resolveStencil = (resolveAspects.resolveAspects & VK_IMAGE_ASPECT_STENCIL_BIT);

                // Skip cases that make no sense for the resolve aspect.
                if (isDepthStencilFormat(format))
                {
                    if (resolveColor)
                        continue;

                    if (resolveDepth && !tcu::hasDepthComponent(tcuFormat.order))
                        continue;

                    if (resolveStencil && !tcu::hasStencilComponent(tcuFormat.order))
                        continue;
                }
                else // Color format.
                {
                    if (resolveDepth || resolveStencil)
                        continue;
                }

                GroupPtr aspectGrp(new tcu::TestCaseGroup(testCtx, resolveAspects.name));

                for (const auto &resolveModeCase : resolveModeCases)
                {
                    const bool isDS = isDepthStencilFormat(format);

                    if (isDS)
                    {
                        // Spec 1.4.317 2025-06-24 for supportedStencilResolveModes:
                        // "VK_RESOLVE_MODE_AVERAGE_BIT must not be included in the set"
                        if (resolveStencil && resolveModeCase.resolveMode == VK_RESOLVE_MODE_AVERAGE_BIT)
                            continue;
                    }
                    else // Color format.
                    {
                        if (isIntFormat(format) || isUintFormat(format))
                        {
                            // VUID-VkRenderingAttachmentInfo-imageView-06130 and others.
                            if (resolveModeCase.resolveMode != VK_RESOLVE_MODE_SAMPLE_ZERO_BIT)
                                continue;
                        }
                        else // Floating point formats
                        {
                            // VUID-VkRenderingAttachmentInfo-imageView-06129 and others.
                            if (resolveModeCase.resolveMode != VK_RESOLVE_MODE_AVERAGE_BIT)
                                continue;
                        }
                    }

                    GroupPtr resolveModeGrp(new tcu::TestCaseGroup(testCtx, resolveModeCase.name));

                    for (const auto &resolveArea : resolveAreaCases)
                    {
                        // Sub-area resolve can only be used with the resolve command, and 3D images cannot be used
                        // in framebuffers.
                        if (static_cast<int>(resolveArea.resolveArea) >= static_cast<int>(ResolveArea::FULL_3D) &&
                            resolveMethodCase.resolveMethod != ResolveMethod::CMD)
                            continue;

                        GroupPtr resolveAreaGrp(new tcu::TestCaseGroup(testCtx, resolveArea.name));

                        for (const auto &srgbFlagsCase : srgbFlagsCases)
                        {
                            if (srgbFlagsCase.sRGBFlags != SRGBFlags::NONE &&
                                resolveModeCase.resolveMode != VK_RESOLVE_MODE_AVERAGE_BIT)
                                continue;

                            // We cannot use the flags if it's not an sRGB format.
                            if (srgbFlagsCase.sRGBFlags != SRGBFlags::NONE && !isSRGB)
                                continue;

                            TestParams params{
                                // clang-format off
                                pipelineConstructionType,
                                resolveMethodCase.resolveMethod,
                                format,
                                format,
                                resolveAspects.resolveAspects,
                                resolveModeCase.resolveMode,
                                resolveArea.resolveArea,
                                srgbFlagsCase.sRGBFlags,
                                // clang-format on
                            };
                            resolveAreaGrp->addChild(new Maint10ResolveCase(testCtx, srgbFlagsCase.name, params));

                            // Add more cases to vary the DS resolve format.
                            if (isDS && resolveMethodCase.resolveMethod == ResolveMethod::CMD)
                            {
                                for (const auto resolveFormat : dsFormats)
                                {
                                    if (resolveFormat == format)
                                        continue;

                                    const auto tcuResolveFormat = mapVkFormat(resolveFormat);

                                    const bool resolveFormatHasDepth = tcu::hasDepthComponent(tcuResolveFormat.order);
                                    const bool resolveFormatHasStencil =
                                        tcu::hasStencilComponent(tcuResolveFormat.order);

                                    if (resolveDepth && !resolveFormatHasDepth)
                                        continue;

                                    if (resolveStencil && !resolveFormatHasStencil)
                                        continue;

                                    if (tcu::hasDepthComponent(tcuFormat.order) && resolveFormatHasDepth)
                                    {
                                        const auto msDepthFormat = getDepthCopyFormat(format);
                                        const auto ssDepthFormat = getDepthCopyFormat(resolveFormat);

                                        if (msDepthFormat != ssDepthFormat)
                                            continue;
                                    }

                                    if (tcu::hasStencilComponent(tcuFormat.order) && resolveFormatHasStencil)
                                    {
                                        const auto msStencilFormat = getStencilCopyFormat(format);
                                        const auto ssStencilFormat = getStencilCopyFormat(resolveFormat);

                                        if (msStencilFormat != ssStencilFormat)
                                            continue;
                                    }

                                    params.ssFormat     = resolveFormat;
                                    const auto testName = srgbFlagsCase.name + std::string("_resolve_to_") +
                                                          getFormatSimpleName(resolveFormat);
                                    resolveAreaGrp->addChild(new Maint10ResolveCase(testCtx, testName, params));
                                }
                            }
                        }

                        resolveModeGrp->addChild(resolveAreaGrp.release());
                    }

                    aspectGrp->addChild(resolveModeGrp.release());
                }

                formatGrp->addChild(aspectGrp.release());
            }

            methodGrp->addChild(formatGrp.release());
        }

        mainGroup->addChild(methodGrp.release());
    }

    return mainGroup.release();
}

} // namespace pipeline
} // namespace vkt
