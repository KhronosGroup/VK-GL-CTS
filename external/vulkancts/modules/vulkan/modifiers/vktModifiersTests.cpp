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
 * \brief Modifiers tests
 *//*--------------------------------------------------------------------*/

#include "vktModifiersTests.hpp"
#include "vktTestCase.hpp"
#include "vktTestGroupUtil.hpp"
#include "vktTestCaseUtil.hpp"
#include "vktExternalMemoryUtil.hpp"
#include "vktImageTestsUtil.hpp"
#include "vkDeviceUtil.hpp"
#include "vkRefUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkBarrierUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkTypeUtil.hpp"
#include "vkFormatLists.hpp"
#include "tcuTestLog.hpp"
#include "tcuTexture.hpp"
#include "tcuTextureUtil.hpp"
#include "tcuImageIO.hpp"
#include "tcuImageCompare.hpp"
#include "tcuMaybe.hpp"
#include "deUniquePtr.hpp"
#include "deStringUtil.hpp"

#include <string>
#include <vector>
#include <algorithm>
#include <iterator>
#include <map>
#include <cstring>

namespace vkt
{
namespace modifiers
{
namespace
{
using namespace vk;
using tcu::TestLog;
using tcu::UVec2;

struct ExplicitModifier
{
    uint64_t modifier;
    uint32_t modifierPlaneCount;
    VkSubresourceLayout *pPlaneLayouts;
};

void checkModifiersSupported(Context &context, VkFormat format)
{
    if (!context.isDeviceFunctionalitySupported("VK_EXT_image_drm_format_modifier"))
        TCU_THROW(NotSupportedError, "VK_EXT_image_drm_format_modifier is not supported");

    if (!context.isInstanceFunctionalitySupported("VK_KHR_get_physical_device_properties2"))
        TCU_THROW(NotSupportedError, "VK_KHR_get_physical_device_properties2 not supported");

    if (!context.isDeviceFunctionalitySupported("VK_KHR_bind_memory2"))
        TCU_THROW(NotSupportedError, "VK_KHR_bind_memory2 not supported");

    if (!context.isDeviceFunctionalitySupported("VK_KHR_image_format_list"))
        TCU_THROW(NotSupportedError, "VK_KHR_image_format_list not supported");

#ifndef CTS_USES_VULKANSC
    if (format == VK_FORMAT_A8_UNORM_KHR || format == VK_FORMAT_A1B5G5R5_UNORM_PACK16_KHR)
        context.requireDeviceFunctionality("VK_KHR_maintenance5");
#endif // CTS_USES_VULKANSC
}

void checkModifiersList2Supported(Context &context, VkFormat fmt)
{
    checkModifiersSupported(context, fmt);

    if (!context.isDeviceFunctionalitySupported("VK_KHR_format_feature_flags2"))
        TCU_THROW(NotSupportedError, "VK_KHR_format_feature_flags2 not supported");
}

std::string getFormatCaseName(VkFormat format)
{
    return de::toLower(de::toString(getFormatStr(format)).substr(10));
}

template <typename ModifierList, typename ModifierProps, VkStructureType modifierListSType>
std::vector<ModifierProps> getDrmFormatModifiers(const InstanceInterface &vki, VkPhysicalDevice physicalDevice,
                                                 VkFormat format)
{
    ModifierList modifierProperties;
    std::memset(&modifierProperties, 0, sizeof(modifierProperties));

    modifierProperties.sType = modifierListSType;
    VkFormatProperties2 formatProperties;
    std::memset(&formatProperties, 0, sizeof(formatProperties));

    std::vector<ModifierProps> drmFormatModifiers;
    formatProperties.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2;
    formatProperties.pNext = &modifierProperties;

    vki.getPhysicalDeviceFormatProperties2(physicalDevice, format, &formatProperties);

    drmFormatModifiers.resize(modifierProperties.drmFormatModifierCount);
    modifierProperties.pDrmFormatModifierProperties = drmFormatModifiers.data();

    vki.getPhysicalDeviceFormatProperties2(physicalDevice, format, &formatProperties);

    return drmFormatModifiers;
}

// Returns true if the image with the given parameters and modifiers supports the given handle type.
bool verifyHandleTypeForFormatModifier(const InstanceInterface &vki, VkPhysicalDevice physicalDevice,
                                       const VkFormat format, const VkImageType imageType,
                                       const VkImageUsageFlags imageUsages,
                                       const VkExternalMemoryHandleTypeFlags handleType,
                                       const uint64_t drmFormatModifier, bool requireNonDedicated = false)
{
    const VkPhysicalDeviceImageDrmFormatModifierInfoEXT imageFormatModifierInfo = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT,
        nullptr,
        drmFormatModifier,
        VK_SHARING_MODE_EXCLUSIVE,
        0,
        nullptr,
    };

    const VkPhysicalDeviceExternalImageFormatInfo externalImageFormatInfo = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
        &imageFormatModifierInfo,
        (VkExternalMemoryHandleTypeFlagBits)handleType,
    };

    const VkPhysicalDeviceImageFormatInfo2 imageFormatInfo = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
        &externalImageFormatInfo,
        format,
        imageType,
        VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
        imageUsages,
        0,
    };

    VkExternalImageFormatProperties externalImageProperties = initVulkanStructure();
    VkImageFormatProperties2 imageProperties                = initVulkanStructure(&externalImageProperties);

    if (vki.getPhysicalDeviceImageFormatProperties2(physicalDevice, &imageFormatInfo, &imageProperties) ==
        VK_ERROR_FORMAT_NOT_SUPPORTED)
        return false;

    vk::VkExternalMemoryFeatureFlags required_bits =
        VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT | VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
    if ((externalImageProperties.externalMemoryProperties.compatibleHandleTypes & handleType) != handleType ||
        !((externalImageProperties.externalMemoryProperties.externalMemoryFeatures & required_bits) == required_bits))
        return false;

    if (requireNonDedicated && (externalImageProperties.externalMemoryProperties.externalMemoryFeatures &
                                VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT))
        return false;

    return true;
}

bool verifyRequiresDedicatedAllocation(const DeviceInterface &vkd, const VkDevice device, const VkImage image)
{
    const vk::VkImageMemoryRequirementsInfo2 requirementInfo = {
        vk::VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
        nullptr,
        image,
    };

    vk::VkMemoryDedicatedRequirements dedicatedRequirements = {
        vk::VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS, nullptr,
        VK_FALSE, // requiresDedicatedAllocation
        VK_FALSE, // prefersDedicatedAllocation
    };

    vk::VkMemoryRequirements2 requirements = {
        vk::VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2,
        &dedicatedRequirements, // pNext
        {0u, 0u, 0u},
    };

    vkd.getImageMemoryRequirements2(device, &requirementInfo, &requirements);

    return dedicatedRequirements.requiresDedicatedAllocation == VK_TRUE;
}

VkImageDrmFormatModifierPropertiesEXT getDrmFormatModifierProperties(const DeviceInterface &vkd, const VkDevice device,
                                                                     const VkImage image)
{
    VkImageDrmFormatModifierPropertiesEXT properties;
    std::memset(&properties, 0, sizeof(properties));
    properties.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_PROPERTIES_EXT;

    VK_CHECK(vkd.getImageDrmFormatModifierPropertiesEXT(device, image, &properties));

    return properties;
}

template <typename FlagsType>
static bool featuresCompatible(FlagsType modifierFeatures, VkFormatFeatureFlags testFeatures)
{
    // All the format feature flags alias with their equivalents in the lower
    // 32 bits of VkFormatFeatureFlags2KHR, so as long as we're casting "up",
    // this should always be safe
    DE_STATIC_ASSERT(sizeof(modifierFeatures) >= sizeof(testFeatures));
    return ((modifierFeatures & static_cast<FlagsType>(testFeatures)) == static_cast<FlagsType>(testFeatures));
}

template <typename ModifierList, typename ModifierProps, VkStructureType modifierListSType>
std::vector<ModifierProps> getExportImportCompatibleModifiers(Context &context, VkFormat format)
{
    const auto &vki = context.getInstanceInterface();
    const auto drmFormatModifiers =
        getDrmFormatModifiers<ModifierList, ModifierProps, modifierListSType>(vki, context.getPhysicalDevice(), format);
    std::vector<ModifierProps> compatibleModifiers;

    if (drmFormatModifiers.empty())
        return compatibleModifiers;

    const VkFormatFeatureFlags testFeatures = (VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                                               VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT);

    for (const auto &modifierProps : drmFormatModifiers)
    {
        if (modifierProps.drmFormatModifierTilingFeatures == 0)
            TCU_FAIL(de::toString(format) + " does not support any DRM modifier tiling features");

        if (!featuresCompatible(modifierProps.drmFormatModifierTilingFeatures, testFeatures))
            continue;

        const auto &modifier = modifierProps.drmFormatModifier;
        const auto supported =
            verifyHandleTypeForFormatModifier(vki, context.getPhysicalDevice(), format, VK_IMAGE_TYPE_2D,
                                              (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT),
                                              VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, modifier);

        if (!supported)
            continue;

        compatibleModifiers.push_back(modifierProps);
    }

    return compatibleModifiers;
}

template <typename ModifierList, typename ModifierProps, VkStructureType modifierListSType>
void checkExportImportExtensions(Context &context, VkFormat format)
{
    if (!context.isDeviceFunctionalitySupported("VK_KHR_external_memory_fd"))
        TCU_THROW(NotSupportedError, "VK_KHR_external_memory_fd not supported");

    if (modifierListSType == VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT)
        checkModifiersSupported(context, format);
    else
        checkModifiersList2Supported(context, format);

    const auto compatibleModifiers =
        getExportImportCompatibleModifiers<ModifierList, ModifierProps, modifierListSType>(context, format);
    if (compatibleModifiers.empty())
        TCU_THROW(NotSupportedError,
                  "Could not find a format modifier supporting required transfer features for " + de::toString(format));
}

bool isModifierCompatibleWithImageProperties(const InstanceInterface &vki, VkPhysicalDevice physicalDevice,
                                             const VkFormat *formats, const uint32_t nFormats,
                                             const VkImageType imageType, const VkImageUsageFlags imageUsages,
                                             const VkExternalMemoryHandleTypeFlags handleType,
                                             const uint64_t drmFormatModifier,
                                             const VkExternalMemoryFeatureFlags requiredFeatures,
                                             VkImageFormatProperties2 &imageProperties)
{
    const VkPhysicalDeviceImageDrmFormatModifierInfoEXT imageFormatModifierInfo = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT,
        nullptr,
        drmFormatModifier,
        VK_SHARING_MODE_EXCLUSIVE,
        0,
        nullptr,
    };

    const VkPhysicalDeviceExternalImageFormatInfo externalImageFormatInfo = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
        &imageFormatModifierInfo,
        (VkExternalMemoryHandleTypeFlagBits)handleType,
    };

    const VkImageFormatListCreateInfo imageFormatListInfo = {
        VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
        &externalImageFormatInfo,
        nFormats,
        formats,
    };

    const VkPhysicalDeviceImageFormatInfo2 imageFormatInfo = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
        &imageFormatListInfo,
        formats[0],
        imageType,
        VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
        imageUsages,
        0,
    };

    VkExternalImageFormatProperties externalImageProperties = initVulkanStructure();
    imageProperties.sType                                   = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
    imageProperties.pNext                                   = &externalImageProperties;

    if (vki.getPhysicalDeviceImageFormatProperties2(physicalDevice, &imageFormatInfo, &imageProperties) ==
        VK_ERROR_FORMAT_NOT_SUPPORTED)
        return false;

    if ((externalImageProperties.externalMemoryProperties.compatibleHandleTypes & handleType) != handleType)
        return false;

    if ((externalImageProperties.externalMemoryProperties.externalMemoryFeatures & requiredFeatures) !=
        requiredFeatures)
        return false;

    return true;
}

template <typename ModifierList, typename ModifierProps, VkStructureType modifierListSType>
tcu::TestStatus listModifiersCase(Context &context, VkFormat format)
{
    TestLog &log                 = context.getTestContext().getLog();
    const InstanceInterface &vki = context.getInstanceInterface();
    const auto drmFormatModifiers =
        getDrmFormatModifiers<ModifierList, ModifierProps, modifierListSType>(vki, context.getPhysicalDevice(), format);
    bool noneCompatible = true;

    if (drmFormatModifiers.empty())
        TCU_THROW(NotSupportedError, de::toString(format) + " does not support any DRM modifiers");

    for (uint32_t m = 0; m < drmFormatModifiers.size(); m++)
    {
        VkImageFormatProperties2 imageProperties{};
        bool isCompatible = isModifierCompatibleWithImageProperties(
            vki, context.getPhysicalDevice(), &format, 1u, VK_IMAGE_TYPE_2D,
            (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT),
            VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, drmFormatModifiers[m].drmFormatModifier,
            VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT | VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT, imageProperties);

        if (!isCompatible)
            continue;
        noneCompatible = false;

        if (drmFormatModifiers[m].drmFormatModifierTilingFeatures == 0)
            TCU_FAIL(de::toString(format) + " does not support any DRM modifier tiling features");

        TCU_CHECK(imageProperties.imageFormatProperties.maxExtent.width >= 1 &&
                  imageProperties.imageFormatProperties.maxExtent.height >= 1);
        TCU_CHECK(imageProperties.imageFormatProperties.maxArrayLayers >= 1);

        log << TestLog::Message << "format modifier " << m << ":\n"
            << drmFormatModifiers[m] << "\n"
            << imageProperties << TestLog::EndMessage;
    }

    if (noneCompatible)
        TCU_THROW(NotSupportedError,
                  de::toString(format) + " does not support any DRM modifiers for the requested image features");

    return tcu::TestStatus::pass("OK");
}

tcu::TestStatus listModifiersConsistency(Context &context, VkFormat format)
{
    const auto ctx = context.getContextCommonData();

    const auto drmFormatModifiers =
        getDrmFormatModifiers<VkDrmFormatModifierPropertiesListEXT, VkDrmFormatModifierPropertiesEXT,
                              VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT>(ctx.vki, ctx.physicalDevice,
                                                                                         format);
    const auto drmFormatModifiers2 =
        getDrmFormatModifiers<VkDrmFormatModifierPropertiesList2EXT, VkDrmFormatModifierProperties2EXT,
                              VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_2_EXT>(ctx.vki, ctx.physicalDevice,
                                                                                           format);

    if (drmFormatModifiers.size() > drmFormatModifiers2.size())
        TCU_FAIL(
            "More modifiers in VkDrmFormatModifierPropertiesListEXT than in VkDrmFormatModifierPropertiesList2EXT");

    // We want to be flexible regarding order, so we index data by DRM format modifier.
    std::map<uint64_t, const VkDrmFormatModifierPropertiesEXT *> drmFormatModifiersMap;
    for (const auto &drmFormatModifier : drmFormatModifiers)
        drmFormatModifiersMap[drmFormatModifier.drmFormatModifier] = &drmFormatModifier;

    std::map<uint64_t, const VkDrmFormatModifierProperties2EXT *> drmFormatModifiersMap2;
    for (const auto &drmFormatModifier2 : drmFormatModifiers2)
        drmFormatModifiersMap2[drmFormatModifier2.drmFormatModifier] = &drmFormatModifier2;

    auto &log = context.getTestContext().getLog();
    bool fail = false;

    for (const auto &keyValue : drmFormatModifiersMap)
    {
        const auto modifier = keyValue.second->drmFormatModifier;
        const auto itr      = drmFormatModifiersMap2.find(modifier);

        if (itr == drmFormatModifiersMap2.end())
        {
            std::ostringstream msg;
            msg << "Modifier " << modifier << " not present in VkDrmFormatModifierPropertiesList2EXT";
            log << tcu::TestLog::Message << msg.str() << tcu::TestLog::EndMessage;
            fail = true;
            continue;
        }

        if (keyValue.second->drmFormatModifierPlaneCount != itr->second->drmFormatModifierPlaneCount)
        {
            std::ostringstream msg;
            msg << "Modifier " << modifier
                << " has mismatching plane counts: " << keyValue.second->drmFormatModifierPlaneCount << " vs "
                << itr->second->drmFormatModifierPlaneCount;
            log << tcu::TestLog::Message << msg.str() << tcu::TestLog::EndMessage;
            fail = true;
        }

        const auto features1 = static_cast<VkFormatFeatureFlags2>(keyValue.second->drmFormatModifierTilingFeatures) &
                               static_cast<VkFlags64>(0x7FFFFFFFu);
        const auto features2 = (itr->second->drmFormatModifierTilingFeatures & static_cast<VkFlags64>(0x7FFFFFFFu));
        const auto commonFeatures = (features1 & features2);

        // features2 may have more bits, but all the bits in features1 would need to be in features2, and all the bits
        // in the LSBs of features2 need to be in features1.
        if (commonFeatures != features1 || commonFeatures != features2)
        {
            std::ostringstream msg;
            msg << "Modifier " << modifier << " has a format features flag mismatch: " << std::hex << "0x" << features1
                << " vs 0x" << features2;
            log << tcu::TestLog::Message << msg.str() << tcu::TestLog::EndMessage;
            fail = true;
        }
    }

    if (fail)
        TCU_FAIL("Inconsistent DRM format modifier lists detected; check log for details --");

    return tcu::TestStatus::pass("Pass");
}

Move<VkImage> createImageNoModifiers(const DeviceInterface &vkd, const VkDevice device,
                                     const VkImageUsageFlags imageUsages, const VkFormat format, const UVec2 &size)
{
    const VkImageCreateInfo createInfo = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        nullptr,
        0,
        VK_IMAGE_TYPE_2D,
        format,
        makeExtent3D(size.x(), size.y(), 1u),
        1u, // mipLevels
        1u, // arrayLayers
        VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_TILING_OPTIMAL,
        imageUsages,
        VK_SHARING_MODE_EXCLUSIVE,
        0u,
        nullptr,
        VK_IMAGE_LAYOUT_UNDEFINED,
    };

    return createImage(vkd, device, &createInfo);
}

Move<VkImage> createImageWithDrmFormatExplicitModifier(
    const DeviceInterface &vkd, const VkDevice device, const VkImageType imageType, const VkImageUsageFlags imageUsages,
    const VkExternalMemoryHandleTypeFlags externalMemoryHandleTypeFlags, const std::vector<VkFormat> &formats,
    const UVec2 &size, const ExplicitModifier drmFormatModifier)
{
    const VkImageDrmFormatModifierExplicitCreateInfoEXT modifierExplicitCreateInfo = {
        VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
        nullptr,
        drmFormatModifier.modifier,
        drmFormatModifier.modifierPlaneCount,
        drmFormatModifier.pPlaneLayouts,
    };

    const VkExternalMemoryImageCreateInfo externalMemoryCreateInfo = {
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        &modifierExplicitCreateInfo,
        externalMemoryHandleTypeFlags,
    };

    const void *pNext = &externalMemoryCreateInfo;
    if (!externalMemoryHandleTypeFlags)
    {
        pNext = &modifierExplicitCreateInfo;
    }

    const VkImageFormatListCreateInfo imageFormatListInfo = {
        VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
        pNext,
        de::sizeU32(formats),
        de::dataOrNull(formats),
    };

    const VkImageCreateInfo createInfo = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        &imageFormatListInfo,
        0,
        imageType,
        formats.front(),
        makeExtent3D(size.x(), size.y(), 1u),
        1u, // mipLevels
        1u, // arrayLayers
        VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
        imageUsages,
        VK_SHARING_MODE_EXCLUSIVE,
        0u,
        nullptr,
        VK_IMAGE_LAYOUT_UNDEFINED,
    };

    return createImage(vkd, device, &createInfo);
}

Move<VkImage> createImageWithDrmFormatModifiers(const DeviceInterface &vkd, const VkDevice device,
                                                const VkImageType imageType, const VkImageUsageFlags imageUsages,
                                                const VkExternalMemoryHandleTypeFlags externalMemoryHandleTypeFlags,
                                                const std::vector<VkFormat> &formats, const UVec2 &size,
                                                const std::vector<uint64_t> &drmFormatModifiers)
{
    const VkImageDrmFormatModifierListCreateInfoEXT modifierListCreateInfo = {
        VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT,
        nullptr,
        (uint32_t)drmFormatModifiers.size(),
        drmFormatModifiers.data(),
    };

    const VkExternalMemoryImageCreateInfo externalMemoryCreateInfo = {
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        &modifierListCreateInfo,
        externalMemoryHandleTypeFlags,
    };

    const void *pNext = &externalMemoryCreateInfo;
    if (!externalMemoryHandleTypeFlags)
    {
        pNext = &modifierListCreateInfo;
    }

    const VkImageFormatListCreateInfo imageFormatListInfo = {
        VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
        pNext,
        static_cast<uint32_t>(formats.size()),
        formats.data(),
    };

    const VkImageCreateInfo createInfo = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        &imageFormatListInfo,
        0,
        imageType,
        formats.front(),
        makeExtent3D(size.x(), size.y(), 1u),
        1u, // mipLevels
        1u, // arrayLayers
        VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
        imageUsages,
        VK_SHARING_MODE_EXCLUSIVE,
        0u,
        nullptr,
        VK_IMAGE_LAYOUT_UNDEFINED,
    };

    return createImage(vkd, device, &createInfo);
}

template <typename ModifierList, typename ModifierProps, VkStructureType modifierListSType>
tcu::TestStatus createImageListModifiersCase(Context &context, const VkFormat format)
{
    const InstanceInterface &vki = context.getInstanceInterface();
    const DeviceInterface &vkd   = context.getDeviceInterface();
    const VkDevice device        = context.getDevice();
    const auto drmFormatModifiers =
        getDrmFormatModifiers<ModifierList, ModifierProps, modifierListSType>(vki, context.getPhysicalDevice(), format);

    if (drmFormatModifiers.empty())
        TCU_THROW(NotSupportedError, de::toString(format) + " does not support any DRM modifiers");

    // Get the list of modifiers supported for some specific image parameters.
    std::vector<uint64_t> modifiers;

    for (const auto &modProps : drmFormatModifiers)
    {
        VkImageFormatProperties2 imgFormatProperties = initVulkanStructure();
        const auto isCompatible                      = isModifierCompatibleWithImageProperties(
            vki, context.getPhysicalDevice(), &format, 1u, VK_IMAGE_TYPE_2D,
            (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT),
            VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, modProps.drmFormatModifier,
            VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT | VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT, imgFormatProperties);
        if (isCompatible)
            modifiers.push_back(modProps.drmFormatModifier);
        if (modProps.drmFormatModifierTilingFeatures == 0)
            TCU_FAIL(de::toString(format) + " does not support any DRM modifier tiling features");
    }

    if (modifiers.empty())
        TCU_THROW(NotSupportedError,
                  de::toString(format) + " does not support any DRM modifiers for the requested image features");

    // Test with lists of compatible modifiers of increasing lengths.
    for (size_t len = 1u; len <= modifiers.size(); ++len)
    {
        std::vector<uint64_t> creationModifiers;
        creationModifiers.reserve(len);
        std::copy_n(begin(modifiers), len, std::back_inserter(creationModifiers));

        VkImageDrmFormatModifierPropertiesEXT properties = initVulkanStructure();

        {
            std::vector<VkFormat> formats(1u, format);
            const auto image = createImageWithDrmFormatModifiers(
                vkd, device, VK_IMAGE_TYPE_2D, (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT), 0,
                formats, UVec2(64, 64), creationModifiers);

            VK_CHECK(vkd.getImageDrmFormatModifierPropertiesEXT(device, *image, &properties));
        }

        if (!de::contains(begin(creationModifiers), end(creationModifiers), properties.drmFormatModifier))
            return tcu::TestStatus::fail("Image created with modifier not specified in the create list");
    }

    return tcu::TestStatus::pass("OK");
}

template <typename ModifierList, typename ModifierProps, VkStructureType modifierListSType>
tcu::TestStatus createAndBoundImageToDmaBufCase(Context &context, const VkFormat format)
{
    const InstanceInterface &vki = context.getInstanceInterface();
    const DeviceInterface &vkd   = context.getDeviceInterface();
    const VkDevice device        = context.getDevice();
    const auto drmFormatModifiers =
        getDrmFormatModifiers<ModifierList, ModifierProps, modifierListSType>(vki, context.getPhysicalDevice(), format);
    const vk::VkImageUsageFlags usage = vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT | vk::VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    if (drmFormatModifiers.empty())
        TCU_THROW(NotSupportedError, de::toString(format) + " does not support any DRM modifiers");

    // Get the list of modifiers supported for some specific image parameters.
    std::vector<uint64_t> modifiers;

    for (const auto &modProps : drmFormatModifiers)
    {
        VkImageFormatProperties2 imgFormatProperties = initVulkanStructure();
        const auto isCompatible                      = isModifierCompatibleWithImageProperties(
            vki, context.getPhysicalDevice(), &format, 1u, VK_IMAGE_TYPE_2D, usage,
            VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, modProps.drmFormatModifier,
            VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT, imgFormatProperties);
        if (isCompatible)
            modifiers.push_back(modProps.drmFormatModifier);
        if (modProps.drmFormatModifierTilingFeatures == 0)
            TCU_FAIL(de::toString(format) + " does not support any DRM modifier tiling features");
    }

    if (modifiers.empty())
        TCU_THROW(NotSupportedError,
                  de::toString(format) + " does not support any DRM modifiers for the requested image features");

    // Test with lists of compatible modifiers of increasing lengths.
    for (size_t len = 1u; len <= modifiers.size(); ++len)
    {
        std::vector<uint64_t> creationModifiers;
        creationModifiers.reserve(len);
        std::copy_n(begin(modifiers), len, std::back_inserter(creationModifiers));

        VkImageDrmFormatModifierPropertiesEXT properties = initVulkanStructure();

        {
            std::vector<VkFormat> formats(1u, format);
            const auto image = createImageWithDrmFormatModifiers(vkd, device, VK_IMAGE_TYPE_2D, usage,
                                                                 VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
                                                                 formats, UVec2(64, 64), creationModifiers);

            VK_CHECK(vkd.getImageDrmFormatModifierPropertiesEXT(device, *image, &properties));

            const vk::VkMemoryRequirements requirements(ExternalMemoryUtil::getImageMemoryRequirements(
                vkd, device, *image, vk::VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT));
            const uint32_t exportedMemoryTypeIndex(ExternalMemoryUtil::chooseMemoryType(requirements.memoryTypeBits));
            const vk::Unique<vk::VkDeviceMemory> memory(
                ExternalMemoryUtil::allocateExportableMemory(vkd, device, requirements.size, exportedMemoryTypeIndex,
                                                             VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, *image));
            ExternalMemoryUtil::NativeHandle handle;

            VK_CHECK(vkd.bindImageMemory(device, *image, *memory, 0u));
            getMemoryNative(vkd, device, *memory, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, handle);
        }
    }

    return tcu::TestStatus::pass("OK");
}

template <typename ModifierList, typename ModifierProps, VkStructureType modifierListSType>
tcu::TestStatus createImageModifierExplicitCase(Context &context, const VkFormat format)
{
    const InstanceInterface &vki = context.getInstanceInterface();
    const DeviceInterface &vkd   = context.getDeviceInterface();
    const VkDevice device        = context.getDevice();
    const auto drmFormatModifiers =
        getDrmFormatModifiers<ModifierList, ModifierProps, modifierListSType>(vki, context.getPhysicalDevice(), format);

    if (drmFormatModifiers.empty())
        TCU_THROW(NotSupportedError, de::toString(format) + " does not support any DRM modifiers");

    // Get the list of modifiers supported for some specific image parameters.
    std::vector<ExplicitModifier> modifiers;

    for (const auto &modProps : drmFormatModifiers)
    {
        if (modProps.drmFormatModifierTilingFeatures == 0)
            TCU_FAIL(de::toString(format) + " does not support any DRM modifier tiling features");

        VkImageFormatProperties2 imgFormatProperties = initVulkanStructure();
        const auto isCompatible                      = isModifierCompatibleWithImageProperties(
            vki, context.getPhysicalDevice(), &format, 1u, VK_IMAGE_TYPE_2D,
            (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT),
            VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, modProps.drmFormatModifier,
            VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT | VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT, imgFormatProperties);
        if (isCompatible)
        {
            const ExplicitModifier modifier{
                modProps.drmFormatModifier,           // modifier
                modProps.drmFormatModifierPlaneCount, // modifierPlaneCount
                nullptr,                              // pPlaneLayouts
            };

            modifiers.push_back(modifier);
        }
    }

    if (modifiers.empty())
        TCU_THROW(NotSupportedError,
                  de::toString(format) + " does not support any DRM modifiers for the requested image features");

    for (auto &modifier : modifiers)
    {
        std::vector<VkFormat> formats(1u, format);
        std::vector<uint64_t> creationModifier(1u, modifier.modifier);

        VkImageDrmFormatModifierPropertiesEXT properties = initVulkanStructure();

        const auto imageRef = createImageWithDrmFormatModifiers(
            vkd, device, VK_IMAGE_TYPE_2D, (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT), 0,
            formats, UVec2(64, 64), creationModifier);

        std::vector<VkSubresourceLayout> planeLayouts;
        for (uint32_t i = 0; i < modifier.modifierPlaneCount; i++)
        {
            VkImageSubresource imageSubresource;
            VkSubresourceLayout subresourceLayout;

            std::memset(&imageSubresource, 0, sizeof(imageSubresource));

            imageSubresource.aspectMask = VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT << i;

            vkd.getImageSubresourceLayout(device, *imageRef, &imageSubresource, &subresourceLayout);

            // From the spec:
            //   VUID-VkImageDrmFormatModifierExplicitCreateInfoEXT-size-02267
            //   For each element of pPlaneLayouts, size must be 0
            //
            //   VUID-VkImageDrmFormatModifierExplicitCreateInfoEXT-arrayPitch-02268
            //   For each element of pPlaneLayouts, arrayPitch must be 0 if VkImageCreateInfo::arrayLayers is 1
            //
            //   VUID-VkImageDrmFormatModifierExplicitCreateInfoEXT-depthPitch-02269
            //   For each element of pPlaneLayouts, depthPitch must be 0 if VkImageCreateInfo::extent.depth is 1
            subresourceLayout.size       = 0;
            subresourceLayout.arrayPitch = 0;
            subresourceLayout.depthPitch = 0;

            planeLayouts.push_back(subresourceLayout);
        }
        modifier.pPlaneLayouts = planeLayouts.data();

        const auto image = createImageWithDrmFormatExplicitModifier(
            vkd, device, VK_IMAGE_TYPE_2D, (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT), 0,
            formats, UVec2(64, 64), modifier);
        VK_CHECK(vkd.getImageDrmFormatModifierPropertiesEXT(device, *image, &properties));

        if (modifier.modifier != properties.drmFormatModifier)
            return tcu::TestStatus::fail("The created image's modifier with an explicit modifier not matched");
    }

    return tcu::TestStatus::pass("OK");
}

uint32_t chooseMemoryType(uint32_t bits)
{
    DE_ASSERT(bits != 0);

    for (uint32_t memoryTypeIndex = 0; (1u << memoryTypeIndex) <= bits; memoryTypeIndex++)
    {
        if ((bits & (1u << memoryTypeIndex)) != 0)
            return memoryTypeIndex;
    }

    DE_FATAL("No supported memory types");
    return -1;
}

template <typename ModifierProps>
bool exportImportMemoryExplicitModifiersCase(Context &context, const QueueData &queueData, const VkFormat format,
                                             const ModifierProps &modifier)
{
    const InstanceInterface &vki = context.getInstanceInterface();
    const DeviceInterface &vkd   = context.getDeviceInterface();
    const VkDevice device        = context.getDevice();

    const auto supported =
        verifyHandleTypeForFormatModifier(vki, context.getPhysicalDevice(), format, VK_IMAGE_TYPE_2D,
                                          (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT),
                                          VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, modifier.drmFormatModifier);

    if (!supported)
        TCU_FAIL("Modifier " + de::toString(modifier.drmFormatModifier) + " for format " + de::toString(format) +
                 " expected to be compatible");

    std::vector<uint64_t> modifiers;
    modifiers.push_back(modifier.drmFormatModifier);

    const UVec2 imageSize(64, 64);
    const tcu::TextureFormat referenceTextureFormat(mapVkFormat(format));
    uint32_t bufferSize = 1 << 16;
    const de::UniquePtr<BufferWithMemory> inputBuffer(new BufferWithMemory(
        vkd, device, context.getDefaultAllocator(), makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT),
        MemoryRequirement::HostVisible));
    tcu::PixelBufferAccess referenceImage(referenceTextureFormat, imageSize.x(), imageSize.y(), 1,
                                          inputBuffer->getAllocation().getHostPtr());
    const de::UniquePtr<BufferWithMemory> outputBuffer(new BufferWithMemory(
        vkd, device, context.getDefaultAllocator(), makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        MemoryRequirement::HostVisible));
    Unique<VkCommandPool> cmdPool(
        createCommandPool(vkd, device, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queueData.familyIndex, nullptr));
    vkt::ExternalMemoryUtil::NativeHandle inputImageMemFd;

    const tcu::TextureFormatInfo formatInfo(tcu::getTextureFormatInfo(referenceTextureFormat));
    tcu::fillWithComponentGradients(referenceImage, formatInfo.valueMin, formatInfo.valueMax);

    flushAlloc(vkd, device, inputBuffer->getAllocation());

    Move<VkImage> srcImage(createImageNoModifiers(
        vkd, device, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, format, UVec2(64, 64)));
    VkMemoryRequirements srcImageMemoryReq        = getImageMemoryRequirements(vkd, device, *srcImage);
    const vk::VkMemoryAllocateInfo allocationInfo = {
        vk::VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        nullptr,
        srcImageMemoryReq.size,
        chooseMemoryType(srcImageMemoryReq.memoryTypeBits),
    };
    vk::Move<vk::VkDeviceMemory> srcMemory(vk::allocateMemory(vkd, device, &allocationInfo));
    VK_CHECK(vkd.bindImageMemory(device, *srcImage, *srcMemory, 0));

    Unique<VkCommandBuffer> cmdBuffer(allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));
    const VkCommandBufferBeginInfo cmdBufferBeginInfo = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        nullptr,
        VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        nullptr,
    };

    VK_CHECK(vkd.beginCommandBuffer(*cmdBuffer, &cmdBufferBeginInfo));

    {
        const VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
        std::vector<VkBufferImageCopy> copies;

        copies.push_back(image::makeBufferImageCopy(makeExtent3D(imageSize.x(), imageSize.y(), 1u), 1u));
        copyBufferToImage(vkd, *cmdBuffer, inputBuffer->get(), bufferSize, copies, aspect, 1, 1, *srcImage,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
    }

    Move<VkImage> dstImage(createImageWithDrmFormatModifiers(
        vkd, device, VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, {format}, UVec2(64, 64), modifiers));
    VkMemoryRequirements dstImageMemoryReq = getImageMemoryRequirements(vkd, device, *dstImage);
    vk::Move<vk::VkDeviceMemory> dstMemory(vkt::ExternalMemoryUtil::allocateExportableMemory(
        vkd, device, dstImageMemoryReq.size, chooseMemoryType(dstImageMemoryReq.memoryTypeBits),
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, *dstImage));

    VK_CHECK(vkd.bindImageMemory(device, *dstImage, *dstMemory, 0));
    const VkImageMemoryBarrier srcImageBarrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                                                  nullptr,                                // const void* pNext;
                                                  VK_ACCESS_TRANSFER_WRITE_BIT,         // VkAccessFlags srcAccessMask;
                                                  VK_ACCESS_TRANSFER_READ_BIT,          // VkAccessFlags dstAccessMask;
                                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout oldLayout;
                                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, // VkImageLayout newLayout;
                                                  VK_QUEUE_FAMILY_IGNORED,              // uint32_t srcQueueFamilyIndex;
                                                  VK_QUEUE_FAMILY_IGNORED,              // uint32_t dstQueueFamilyIndex;
                                                  *srcImage,                            // VkImage image;
                                                  {
                                                      // VkImageSubresourceRange subresourceRange;
                                                      VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
                                                      0u,                        // uint32_t baseMipLevel;
                                                      1u,                        // uint32_t mipLevels;
                                                      0u,                        // uint32_t baseArraySlice;
                                                      1u                         // uint32_t arraySize;
                                                  }};
    const VkImageMemoryBarrier dstImageBarrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                                                  nullptr,                                // const void* pNext;
                                                  VK_ACCESS_TRANSFER_READ_BIT,          // VkAccessFlags srcAccessMask;
                                                  VK_ACCESS_TRANSFER_WRITE_BIT,         // VkAccessFlags dstAccessMask;
                                                  VK_IMAGE_LAYOUT_UNDEFINED,            // VkImageLayout oldLayout;
                                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout newLayout;
                                                  VK_QUEUE_FAMILY_IGNORED,              // uint32_t srcQueueFamilyIndex;
                                                  VK_QUEUE_FAMILY_IGNORED,              // uint32_t dstQueueFamilyIndex;
                                                  *dstImage,                            // VkImage image;
                                                  {
                                                      // VkImageSubresourceRange subresourceRange;
                                                      VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
                                                      0u,                        // uint32_t baseMipLevel;
                                                      1u,                        // uint32_t mipLevels;
                                                      0u,                        // uint32_t baseArraySlice;
                                                      1u                         // uint32_t arraySize;
                                                  }};
    vkd.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, nullptr, 0, nullptr, 1, &srcImageBarrier);
    vkd.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, nullptr, 0, nullptr, 1, &dstImageBarrier);

    VkImageCopy imageCopy{
        {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {64, 64, 1},
    };
    vkd.cmdCopyImage(*cmdBuffer, *srcImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *dstImage,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &imageCopy);

    const VkImageMemoryBarrier exportImageBarrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                                                     nullptr,                                // const void* pNext;
                                                     VK_ACCESS_TRANSFER_WRITE_BIT, // VkAccessFlags dstAccessMask;
                                                     VK_ACCESS_TRANSFER_WRITE_BIT, // VkAccessFlags srcAccessMask;
                                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout oldLayout;
                                                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, // VkImageLayout newLayout;
                                                     queueData.familyIndex,       // uint32_t dstQueueFamilyIndex;
                                                     VK_QUEUE_FAMILY_FOREIGN_EXT, // uint32_t srcQueueFamilyIndex;
                                                     *dstImage,                   // VkImage image;
                                                     {
                                                         // VkImageSubresourceRange subresourceRange;
                                                         VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
                                                         0u,                        // uint32_t baseMipLevel;
                                                         1u,                        // uint32_t mipLevels;
                                                         0u,                        // uint32_t baseArraySlice;
                                                         1u                         // uint32_t arraySize;
                                                     }};

    vkd.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, nullptr, 0, nullptr, 1, &exportImageBarrier);
    VK_CHECK(vkd.endCommandBuffer(*cmdBuffer));
    submitCommandsAndWait(vkd, device, queueData.handle, *cmdBuffer);

    VkImageDrmFormatModifierPropertiesEXT properties = getDrmFormatModifierProperties(vkd, device, *dstImage);
    TCU_CHECK(properties.drmFormatModifier == modifiers.front());

    inputImageMemFd =
        vkt::ExternalMemoryUtil::getMemoryFd(vkd, device, *dstMemory, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT);

    ExplicitModifier explicitModifier = {
        modifier.drmFormatModifier, modifier.drmFormatModifierPlaneCount,
        nullptr, // pPlaneLayouts
    };
    std::vector<VkSubresourceLayout> planeLayouts;
    for (uint32_t i = 0; i < modifier.drmFormatModifierPlaneCount; i++)
    {
        VkImageSubresource imageSubresource;
        VkSubresourceLayout subresourceLayout;

        std::memset(&imageSubresource, 0, sizeof(imageSubresource));

        imageSubresource.aspectMask = VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT << i;

        vkd.getImageSubresourceLayout(device, *dstImage, &imageSubresource, &subresourceLayout);

        subresourceLayout.size       = 0;
        subresourceLayout.arrayPitch = 0;
        subresourceLayout.depthPitch = 0;

        planeLayouts.push_back(subresourceLayout);
    }
    explicitModifier.pPlaneLayouts = planeLayouts.data();

    Move<VkImage> importedSrcImage(createImageWithDrmFormatExplicitModifier(
        vkd, device, VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, {format}, UVec2(64, 64), explicitModifier));

    VkMemoryRequirements importedSrcImageMemoryReq = getImageMemoryRequirements(vkd, device, *importedSrcImage);

    Move<VkDeviceMemory> importedMemory(vkt::ExternalMemoryUtil::importDedicatedMemory(
        vkd, device, *importedSrcImage, importedSrcImageMemoryReq, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, ~0u,
        inputImageMemFd));

    VK_CHECK(vkd.bindImageMemory(device, *importedSrcImage, *importedMemory, 0));

    Move<VkImage> outImage(createImageNoModifiers(
        vkd, device, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, format, UVec2(64, 64)));
    VkMemoryRequirements outImageMemoryReq           = getImageMemoryRequirements(vkd, device, *outImage);
    const vk::VkMemoryAllocateInfo outAllocationInfo = {
        vk::VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        nullptr,
        outImageMemoryReq.size,
        chooseMemoryType(outImageMemoryReq.memoryTypeBits),
    };
    vk::Move<vk::VkDeviceMemory> outMemory(vk::allocateMemory(vkd, device, &outAllocationInfo));
    VK_CHECK(vkd.bindImageMemory(device, *outImage, *outMemory, 0));

    Unique<VkCommandBuffer> cmdBuffer2(allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));
    VK_CHECK(vkd.beginCommandBuffer(*cmdBuffer2, &cmdBufferBeginInfo));

    const VkImageMemoryBarrier importedImageBarrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                                                       nullptr,                                // const void* pNext;
                                                       VK_ACCESS_TRANSFER_WRITE_BIT, // VkAccessFlags srcAccessMask;
                                                       VK_ACCESS_TRANSFER_READ_BIT,  // VkAccessFlags dstAccessMask;
                                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout oldLayout;
                                                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, // VkImageLayout newLayout;
                                                       VK_QUEUE_FAMILY_FOREIGN_EXT, // uint32_t srcQueueFamilyIndex;
                                                       queueData.familyIndex,       // uint32_t dstQueueFamilyIndex;
                                                       *importedSrcImage,           // VkImage image;
                                                       {
                                                           // VkImageSubresourceRange subresourceRange;
                                                           VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
                                                           0u,                        // uint32_t baseMipLevel;
                                                           1u,                        // uint32_t mipLevels;
                                                           0u,                        // uint32_t baseArraySlice;
                                                           1u                         // uint32_t arraySize;
                                                       }};
    const VkImageMemoryBarrier outImageBarrier      = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                                                       nullptr,                                // const void* pNext;
                                                       VK_ACCESS_TRANSFER_READ_BIT,  // VkAccessFlags srcAccessMask;
                                                       VK_ACCESS_TRANSFER_WRITE_BIT, // VkAccessFlags dstAccessMask;
                                                       VK_IMAGE_LAYOUT_UNDEFINED,    // VkImageLayout oldLayout;
                                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout newLayout;
                                                       VK_QUEUE_FAMILY_IGNORED, // uint32_t srcQueueFamilyIndex;
                                                       VK_QUEUE_FAMILY_IGNORED, // uint32_t dstQueueFamilyIndex;
                                                       *outImage,               // VkImage image;
                                                       {
                                                      // VkImageSubresourceRange subresourceRange;
                                                      VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
                                                      0u,                        // uint32_t baseMipLevel;
                                                      1u,                        // uint32_t mipLevels;
                                                      0u,                        // uint32_t baseArraySlice;
                                                      1u                         // uint32_t arraySize;
                                                  }};

    vkd.cmdPipelineBarrier(*cmdBuffer2, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, nullptr, 0, nullptr, 1, &importedImageBarrier);
    vkd.cmdPipelineBarrier(*cmdBuffer2, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, nullptr, 0, nullptr, 1, &outImageBarrier);

    VkImageCopy imageCopy2{
        {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {64, 64, 1},
    };
    vkd.cmdCopyImage(*cmdBuffer2, *importedSrcImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *outImage,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &imageCopy2);

    copyImageToBuffer(vkd, *cmdBuffer2, *outImage, outputBuffer->get(), tcu::IVec2(imageSize.x(), imageSize.y()),
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1);

    VK_CHECK(vkd.endCommandBuffer(*cmdBuffer2));

    submitCommandsAndWait(vkd, device, queueData.handle, *cmdBuffer2);

    tcu::ConstPixelBufferAccess result(referenceTextureFormat, imageSize.x(), imageSize.y(), 1,
                                       outputBuffer->getAllocation().getHostPtr());
    const tcu::UVec4 threshold(0u);

    invalidateAlloc(vkd, device, outputBuffer->getAllocation());

    return tcu::intThresholdCompare(context.getTestContext().getLog(), "Compare", "Result comparison", referenceImage,
                                    result, threshold, tcu::COMPARE_LOG_ON_ERROR);
}

template <typename ModifierList, typename ModifierProps, VkStructureType modifierListSType>
tcu::TestStatus exportImportMemoryExplicitModifiersCase(Context &context, const QueueData &queueData,
                                                        const VkFormat format)
{
    const auto compatibleModifiers =
        getExportImportCompatibleModifiers<ModifierList, ModifierProps, modifierListSType>(context, format);

    if (compatibleModifiers.empty())
        TCU_FAIL("Expected non-empty list of compatible modifiers for the given format");

    for (const auto &modifier : compatibleModifiers)
    {
        if (!exportImportMemoryExplicitModifiersCase(context, queueData, format, modifier))
            return tcu::TestStatus::fail("Unexpected copy image result");
    }

    return tcu::TestStatus::pass("OK");
}

template <typename ModifierProps>
bool exportImportMemoryExplicitModifiersWithSuballocationCase(Context &context, const QueueData &queueData,
                                                              const VkFormat format, const ModifierProps &modifier)
{
    const InstanceInterface &vki = context.getInstanceInterface();
    const DeviceInterface &vkd   = context.getDeviceInterface();
    const VkDevice device        = context.getDevice();

    const auto supported = verifyHandleTypeForFormatModifier(
        vki, context.getPhysicalDevice(), format, VK_IMAGE_TYPE_2D,
        (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT),
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, modifier.drmFormatModifier, true);

    if (!supported)
        TCU_THROW(NotSupportedError, "require dedicated memory");

    std::vector<uint64_t> modifiers;
    modifiers.push_back(modifier.drmFormatModifier);

    const UVec2 imageSize(64, 64);
    const tcu::TextureFormat referenceTextureFormat(mapVkFormat(format));
    uint32_t bufferSize = 1 << 16;
    const de::UniquePtr<BufferWithMemory> inputBuffer(new BufferWithMemory(
        vkd, device, context.getDefaultAllocator(), makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT),
        MemoryRequirement::HostVisible));
    tcu::PixelBufferAccess referenceImage(referenceTextureFormat, imageSize.x(), imageSize.y(), 1,
                                          inputBuffer->getAllocation().getHostPtr());

    const de::UniquePtr<BufferWithMemory> outputBuffer(new BufferWithMemory(
        vkd, device, context.getDefaultAllocator(), makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        MemoryRequirement::HostVisible));
    const de::UniquePtr<BufferWithMemory> outputSubBuffer(new BufferWithMemory(
        vkd, device, context.getDefaultAllocator(), makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        MemoryRequirement::HostVisible));

    Unique<VkCommandPool> cmdPool(
        createCommandPool(vkd, device, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queueData.familyIndex, nullptr));
    vkt::ExternalMemoryUtil::NativeHandle inputImageMemFd;

    const tcu::TextureFormatInfo formatInfo(tcu::getTextureFormatInfo(referenceTextureFormat));
    tcu::fillWithComponentGradients(referenceImage, formatInfo.valueMin, formatInfo.valueMax);

    flushAlloc(vkd, device, inputBuffer->getAllocation());

    Move<VkImage> srcImage(createImageNoModifiers(
        vkd, device, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, format, UVec2(64, 64)));
    VkMemoryRequirements srcImageMemoryReq        = getImageMemoryRequirements(vkd, device, *srcImage);
    const vk::VkMemoryAllocateInfo allocationInfo = {
        vk::VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        nullptr,
        srcImageMemoryReq.size,
        chooseMemoryType(srcImageMemoryReq.memoryTypeBits),
    };
    vk::Move<vk::VkDeviceMemory> srcMemory(vk::allocateMemory(vkd, device, &allocationInfo));
    VK_CHECK(vkd.bindImageMemory(device, *srcImage, *srcMemory, 0));

    Unique<VkCommandBuffer> cmdBuffer(allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));
    const VkCommandBufferBeginInfo cmdBufferBeginInfo = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        nullptr,
        VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        (const VkCommandBufferInheritanceInfo *)nullptr,
    };

    VK_CHECK(vkd.beginCommandBuffer(*cmdBuffer, &cmdBufferBeginInfo));

    {
        const VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
        std::vector<VkBufferImageCopy> copies;

        copies.push_back(image::makeBufferImageCopy(makeExtent3D(imageSize.x(), imageSize.y(), 1u), 1u));
        copyBufferToImage(vkd, *cmdBuffer, inputBuffer->get(), bufferSize, copies, aspect, 1, 1, *srcImage,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
    }

    Move<VkImage> dstImage(createImageWithDrmFormatModifiers(
        vkd, device, VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, {format}, UVec2(64, 64), modifiers));
    Move<VkImage> dstSubImage(createImageWithDrmFormatModifiers(
        vkd, device, VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, {format}, UVec2(64, 64), modifiers));

    bool requiresDedicated = verifyRequiresDedicatedAllocation(vkd, device, *dstImage);
    if (requiresDedicated)
    {
        TCU_THROW(NotSupportedError, "requires dedicated allocation");
    }

    bool requiresSubDedicated = verifyRequiresDedicatedAllocation(vkd, device, *dstSubImage);
    if (requiresSubDedicated)
    {
        TCU_THROW(NotSupportedError, "requires dedicated allocation");
    }

    VkMemoryRequirements dstImageMemoryReq    = getImageMemoryRequirements(vkd, device, *dstImage);
    VkMemoryRequirements dstSubImageMemoryReq = getImageMemoryRequirements(vkd, device, *dstSubImage);

    // Align the size of the first image
    VkDeviceSize alignedDstImageSize =
        (dstImageMemoryReq.size + dstImageMemoryReq.alignment - 1) & ~(dstImageMemoryReq.alignment - 1);

    // Align the size of the second image
    VkDeviceSize alignedDstSubImageSize =
        (dstSubImageMemoryReq.size + dstSubImageMemoryReq.alignment - 1) & ~(dstSubImageMemoryReq.alignment - 1);

    VkDeviceSize totalSize   = alignedDstImageSize + alignedDstSubImageSize;
    uint32_t memoryTypeIndex = chooseMemoryType(dstImageMemoryReq.memoryTypeBits & dstSubImageMemoryReq.memoryTypeBits);

    const VkExportMemoryAllocateInfo exportInfo = {VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, nullptr,
                                                   VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};

    const VkMemoryAllocateInfo allocInfo = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &exportInfo, totalSize,
                                            memoryTypeIndex};

    vk::Move<vk::VkDeviceMemory> dstMemory = vk::allocateMemory(vkd, device, &allocInfo);

    VK_CHECK(vkd.bindImageMemory(device, *dstImage, *dstMemory, 0));
    VK_CHECK(vkd.bindImageMemory(device, *dstSubImage, *dstMemory, alignedDstImageSize));

    const VkImageMemoryBarrier srcImageBarrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                                                  nullptr,                                // const void* pNext;
                                                  VK_ACCESS_TRANSFER_WRITE_BIT,         // VkAccessFlags srcAccessMask;
                                                  VK_ACCESS_TRANSFER_READ_BIT,          // VkAccessFlags dstAccessMask;
                                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout oldLayout;
                                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, // VkImageLayout newLayout;
                                                  VK_QUEUE_FAMILY_IGNORED,              // uint32_t srcQueueFamilyIndex;
                                                  VK_QUEUE_FAMILY_IGNORED,              // uint32_t dstQueueFamilyIndex;
                                                  *srcImage,                            // VkImage image;
                                                  {
                                                      // VkImageSubresourceRange subresourceRange;
                                                      VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
                                                      0u,                        // uint32_t                baseMipLeve
                                                      1u,                        // uint32_t mipLevels;
                                                      0u,                        // uint32_t baseArraySlice;
                                                      1u                         // uint32_t arraySize;
                                                  }};
    const VkImageMemoryBarrier dstImageBarrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                                                  nullptr,                                // const void* pNext;
                                                  VK_ACCESS_TRANSFER_READ_BIT,          // VkAccessFlags srcAccessMask;
                                                  VK_ACCESS_TRANSFER_WRITE_BIT,         // VkAccessFlags dstAccessMask;
                                                  VK_IMAGE_LAYOUT_UNDEFINED,            // VkImageLayout oldLayout;
                                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout newLayout;
                                                  VK_QUEUE_FAMILY_IGNORED,              // uint32_t srcQueueFamilyIndex;
                                                  VK_QUEUE_FAMILY_IGNORED,              // uint32_t dstQueueFamilyIndex;
                                                  *dstImage,                            // VkImage image;
                                                  {
                                                      // VkImageSubresourceRange subresourceRange;
                                                      VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
                                                      0u,                        // uint32_t baseMipLevel;
                                                      1u,                        // uint32_t mipLevels;
                                                      0u,                        // uint32_t baseArraySlice;
                                                      1u                         // uint32_t arraySize;
                                                  }};

    const VkImageMemoryBarrier dstSubImageBarrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                                                     nullptr,                                // const void* pNext;
                                                     VK_ACCESS_TRANSFER_READ_BIT,  // VkAccessFlags srcAccessMask;
                                                     VK_ACCESS_TRANSFER_WRITE_BIT, // VkAccessFlags dstAccessMask;
                                                     VK_IMAGE_LAYOUT_UNDEFINED,    // VkImageLayout oldLayout;
                                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout newLayout;
                                                     VK_QUEUE_FAMILY_IGNORED, // uint32_t srcQueueFamilyIndex;
                                                     VK_QUEUE_FAMILY_IGNORED, // uint32_t dstQueueFamilyIndex;
                                                     *dstSubImage,            // VkImage image;
                                                     {
                                                         // VkImageSubresourceRange subresourceRange;
                                                         VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
                                                         0u,                        // uint32_t baseMipLevel;
                                                         1u,                        // uint32_t mipLevels;
                                                         0u,                        // uint32_t baseArraySlice;
                                                         1u                         // uint32_t arraySize;
                                                     }};

    vkd.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, (const VkMemoryBarrier *)nullptr, 0,
                           (const VkBufferMemoryBarrier *)nullptr, 1, &srcImageBarrier);
    vkd.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, (const VkMemoryBarrier *)nullptr, 0,
                           (const VkBufferMemoryBarrier *)nullptr, 1, &dstImageBarrier);
    vkd.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, (const VkMemoryBarrier *)nullptr, 0,
                           (const VkBufferMemoryBarrier *)nullptr, 1, &dstSubImageBarrier);

    VkImageCopy imageCopy{
        {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {64, 64, 1},
    };
    vkd.cmdCopyImage(*cmdBuffer, *srcImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *dstImage,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &imageCopy);
    vkd.cmdCopyImage(*cmdBuffer, *srcImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *dstSubImage,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &imageCopy);

    const VkImageMemoryBarrier exportImageBarrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                                                     nullptr,                                // const void* pNext;
                                                     VK_ACCESS_TRANSFER_WRITE_BIT, // VkAccessFlags dstAccessMask;
                                                     VK_ACCESS_TRANSFER_READ_BIT,  // VkAccessFlags srcAccessMask;
                                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout oldLayout;
                                                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, // VkImageLayout newLayout;
                                                     queueData.familyIndex,       // uint32_t dstQueueFamilyIndex;
                                                     VK_QUEUE_FAMILY_FOREIGN_EXT, // uint32_t srcQueueFamilyIndex;
                                                     *dstImage,                   // VkImage image;
                                                     {
                                                         // VkImageSubresourceRange subresourceRange;
                                                         VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
                                                         0u,                        // uint32_t baseMipLevel;
                                                         1u,                        // uint32_t mipLevels;
                                                         0u,                        // uint32_t baseArraySlice;
                                                         1u                         // uint32_t arraySize;
                                                     }};

    const VkImageMemoryBarrier exportSubImageBarrier = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
        nullptr,                                // const void* pNext;
        VK_ACCESS_TRANSFER_WRITE_BIT,           // VkAccessFlags dstAccessMask;
        VK_ACCESS_TRANSFER_READ_BIT,            // VkAccessFlags srcAccessMask;
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,   // VkImageLayout oldLayout;
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,   // VkImageLayout newLayout;
        queueData.familyIndex,                  // uint32_t dstQueueFamilyIndex;
        VK_QUEUE_FAMILY_FOREIGN_EXT,            // uint32_t srcQueueFamilyIndex;
        *dstSubImage,                           // VkImage image;
        {
            // VkImageSubresourceRange subresourceRange;
            VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
            0u,                        // uint32_t baseMipLevel;
            1u,                        // uint32_t mipLevels;
            0u,                        // uint32_t baseArraySlice;
            1u                         // uint32_t arraySize;
        }};
    vkd.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, (const VkMemoryBarrier *)nullptr, 0,
                           (const VkBufferMemoryBarrier *)nullptr, 1, &exportImageBarrier);
    vkd.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, (const VkMemoryBarrier *)nullptr, 0,
                           (const VkBufferMemoryBarrier *)nullptr, 1, &exportSubImageBarrier);

    VK_CHECK(vkd.endCommandBuffer(*cmdBuffer));
    submitCommandsAndWait(vkd, device, queueData.handle, *cmdBuffer);

    VkImageDrmFormatModifierPropertiesEXT dstProperties = getDrmFormatModifierProperties(vkd, device, *dstImage);
    TCU_CHECK(dstProperties.drmFormatModifier == modifiers.front());

    VkImageDrmFormatModifierPropertiesEXT subDstProperties = getDrmFormatModifierProperties(vkd, device, *dstImage);
    TCU_CHECK(subDstProperties.drmFormatModifier == modifiers.front());

    inputImageMemFd =
        vkt::ExternalMemoryUtil::getMemoryFd(vkd, device, *dstMemory, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT);

    ExplicitModifier explicitModifier = {
        modifier.drmFormatModifier, modifier.drmFormatModifierPlaneCount,
        nullptr, // pPlaneLayouts
    };
    std::vector<VkSubresourceLayout> planeLayouts;
    for (uint32_t i = 0; i < modifier.drmFormatModifierPlaneCount; i++)
    {
        VkImageSubresource imageSubresource;
        VkSubresourceLayout subresourceLayout;

        std::memset(&imageSubresource, 0, sizeof(imageSubresource));

        imageSubresource.aspectMask = VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT << i;

        vkd.getImageSubresourceLayout(device, *dstImage, &imageSubresource, &subresourceLayout);

        subresourceLayout.size       = 0;
        subresourceLayout.arrayPitch = 0;
        subresourceLayout.depthPitch = 0;

        planeLayouts.push_back(subresourceLayout);
    }
    explicitModifier.pPlaneLayouts = planeLayouts.data();

    Move<VkImage> importedSrcImage(createImageWithDrmFormatExplicitModifier(
        vkd, device, VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, {format}, UVec2(64, 64), explicitModifier));

    Move<VkImage> importedSrcSubImage(createImageWithDrmFormatExplicitModifier(
        vkd, device, VK_IMAGE_TYPE_2D, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, {format}, UVec2(64, 64), explicitModifier));

    VkMemoryRequirements importedSingleSrcImageMemoryReq = getImageMemoryRequirements(vkd, device, *importedSrcImage);
    VkMemoryRequirements importedSrcImageMemoryReq       = importedSingleSrcImageMemoryReq;

    // Calculate the size for two images while respecting alignment
    VkDeviceSize alignedSingleImageSize =
        (importedSingleSrcImageMemoryReq.size + importedSingleSrcImageMemoryReq.alignment - 1) &
        ~(importedSingleSrcImageMemoryReq.alignment - 1);
    importedSrcImageMemoryReq.size = alignedSingleImageSize * 2;

    Move<VkDeviceMemory> importedMemory = importMemory(
        vkd, device, importedSrcImageMemoryReq, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, ~0u, inputImageMemFd);

    VK_CHECK(vkd.bindImageMemory(device, *importedSrcImage, *importedMemory, 0));
    VK_CHECK(vkd.bindImageMemory(device, *importedSrcSubImage, *importedMemory, alignedSingleImageSize));

    Move<VkImage> outImage(createImageNoModifiers(
        vkd, device, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, format, UVec2(64, 64)));

    Move<VkImage> outSubImage(createImageNoModifiers(
        vkd, device, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, format, UVec2(64, 64)));

    VkMemoryRequirements outImageMemoryReq           = getImageMemoryRequirements(vkd, device, *outImage);
    const auto perImageSize                          = de::roundUp(outImageMemoryReq.size, outImageMemoryReq.alignment);
    const vk::VkMemoryAllocateInfo outAllocationInfo = {
        vk::VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        nullptr,
        perImageSize * 2,
        chooseMemoryType(outImageMemoryReq.memoryTypeBits),
    };

    vk::Move<vk::VkDeviceMemory> outMemory(vk::allocateMemory(vkd, device, &outAllocationInfo));
    VK_CHECK(vkd.bindImageMemory(device, *outImage, *outMemory, 0));
    VK_CHECK(vkd.bindImageMemory(device, *outSubImage, *outMemory, perImageSize));

    Unique<VkCommandBuffer> cmdBuffer2(allocateCommandBuffer(vkd, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));
    VK_CHECK(vkd.beginCommandBuffer(*cmdBuffer2, &cmdBufferBeginInfo));

    const VkImageMemoryBarrier importedImageBarrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                                                       nullptr,                                // const void* pNext;
                                                       VK_ACCESS_TRANSFER_WRITE_BIT, // VkAccessFlags srcAccessMask;
                                                       VK_ACCESS_TRANSFER_READ_BIT,  // VkAccessFlags dstAccessMask;
                                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout oldLayout;
                                                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, // VkImageLayout newLayout;
                                                       VK_QUEUE_FAMILY_FOREIGN_EXT, // uint32_t srcQueueFamilyIndex;
                                                       queueData.familyIndex,       // uint32_t dstQueueFamilyIndex;
                                                       *importedSrcImage,           // VkImage image;
                                                       {
                                                           // VkImageSubresourceRange subresourceRange;
                                                           VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
                                                           0u,                        // uint32_t baseMipLevel;
                                                           1u,                        // uint32_t mipLevels;
                                                           0u,                        // uint32_t baseArraySlice;
                                                           1u                         // uint32_t arraySize;
                                                       }};

    const VkImageMemoryBarrier importedSubImageBarrier = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
        nullptr,                                // const void* pNext;
        VK_ACCESS_TRANSFER_WRITE_BIT,           // VkAccessFlags srcAccessMask;
        VK_ACCESS_TRANSFER_READ_BIT,            // VkAccessFlags dstAccessMask;
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,   // VkImageLayout oldLayout;
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,   // VkImageLayout newLayout;
        VK_QUEUE_FAMILY_FOREIGN_EXT,            // uint32_t srcQueueFamilyIndex;
        queueData.familyIndex,                  // uint32_t dstQueueFamilyIndex;
        *importedSrcSubImage,                   // VkImage image;
        {
            // VkImageSubresourceRange subresourceRange;
            VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
            0u,                        // uint32_t baseMipLevel;
            1u,                        // uint32_t mipLevels;
            0u,                        // uint32_t baseArraySlice;
            1u                         // uint32_t arraySize;
        }};

    const VkImageMemoryBarrier outImageBarrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                                                  nullptr,                                // const void* pNext;
                                                  VK_ACCESS_TRANSFER_READ_BIT,          // VkAccessFlags srcAccessMask;
                                                  VK_ACCESS_TRANSFER_WRITE_BIT,         // VkAccessFlags dstAccessMask;
                                                  VK_IMAGE_LAYOUT_UNDEFINED,            // VkImageLayout oldLayout;
                                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout newLayout;
                                                  VK_QUEUE_FAMILY_IGNORED,              // uint32_t srcQueueFamilyIndex;
                                                  VK_QUEUE_FAMILY_IGNORED,              // uint32_t dstQueueFamilyIndex;
                                                  *outImage,                            // VkImage image;
                                                  {
                                                      // VkImageSubresourceRange subresourceRange;
                                                      VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
                                                      0u,                        // uint32_t baseMipLevel;
                                                      1u,                        // uint32_t mipLevels;
                                                      0u,                        // uint32_t baseArraySlice;
                                                      1u                         // uint32_t arraySize;
                                                  }};

    const VkImageMemoryBarrier outSubImageBarrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                                                     nullptr,                                // const void* pNext;
                                                     VK_ACCESS_TRANSFER_READ_BIT,  // VkAccessFlags srcAccessMask;
                                                     VK_ACCESS_TRANSFER_WRITE_BIT, // VkAccessFlags dstAccessMask;
                                                     VK_IMAGE_LAYOUT_UNDEFINED,    // VkImageLayout oldLayout;
                                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout newLayout;
                                                     VK_QUEUE_FAMILY_IGNORED, // uint32_t srcQueueFamilyIndex;
                                                     VK_QUEUE_FAMILY_IGNORED, // uint32_t dstQueueFamilyIndex;
                                                     *outSubImage,            // VkImage image;
                                                     {
                                                         // VkImageSubresourceRange subresourceRange;
                                                         VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
                                                         0u,                        // uint32_t baseMipLevel;
                                                         1u,                        // uint32_t mipLevels;
                                                         0u,                        // uint32_t baseArraySlice;
                                                         1u                         // uint32_t arraySize;
                                                     }};
    vkd.cmdPipelineBarrier(*cmdBuffer2, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, (const VkMemoryBarrier *)nullptr, 0,
                           (const VkBufferMemoryBarrier *)nullptr, 1, &importedImageBarrier);
    vkd.cmdPipelineBarrier(*cmdBuffer2, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, nullptr, 0, nullptr, 1, &importedSubImageBarrier);
    vkd.cmdPipelineBarrier(*cmdBuffer2, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, (const VkMemoryBarrier *)nullptr, 0,
                           (const VkBufferMemoryBarrier *)nullptr, 1, &outImageBarrier);
    vkd.cmdPipelineBarrier(*cmdBuffer2, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           (VkDependencyFlags)0, 0, (const VkMemoryBarrier *)nullptr, 0,
                           (const VkBufferMemoryBarrier *)nullptr, 1, &outSubImageBarrier);

    VkImageCopy imageCopy2{
        {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {64, 64, 1},
    };
    vkd.cmdCopyImage(*cmdBuffer2, *importedSrcImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *outImage,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &imageCopy2);
    vkd.cmdCopyImage(*cmdBuffer2, *importedSrcSubImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *outSubImage,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &imageCopy2);

    copyImageToBuffer(vkd, *cmdBuffer2, *outImage, outputBuffer->get(), tcu::IVec2(imageSize.x(), imageSize.y()),
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1);

    copyImageToBuffer(vkd, *cmdBuffer2, *outSubImage, outputSubBuffer->get(), tcu::IVec2(imageSize.x(), imageSize.y()),
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1);

    VK_CHECK(vkd.endCommandBuffer(*cmdBuffer2));

    submitCommandsAndWait(vkd, device, queueData.handle, *cmdBuffer2);

    tcu::ConstPixelBufferAccess primeImageResult(referenceTextureFormat, imageSize.x(), imageSize.y(), 1,
                                                 outputBuffer->getAllocation().getHostPtr());
    tcu::ConstPixelBufferAccess subImageResult(referenceTextureFormat, imageSize.x(), imageSize.y(), 1,
                                               outputBuffer->getAllocation().getHostPtr());
    const tcu::UVec4 threshold(0u);

    invalidateAlloc(vkd, device, outputBuffer->getAllocation());

    bool primeResult =
        tcu::intThresholdCompare(context.getTestContext().getLog(), "Prime image compare", "Result comparison",
                                 referenceImage, primeImageResult, threshold, tcu::COMPARE_LOG_ON_ERROR);
    bool subResult =
        tcu::intThresholdCompare(context.getTestContext().getLog(), "Suballocated image compare", "Result comparison",
                                 referenceImage, subImageResult, threshold, tcu::COMPARE_LOG_ON_ERROR);

    return primeResult && subResult;
}

template <typename ModifierList, typename ModifierProps, VkStructureType modifierListSType>
tcu::TestStatus exportImportMemoryExplicitModifiersWithSuballocationCase(Context &context, const QueueData &queueData,
                                                                         const VkFormat format)
{
    const auto compatibleModifiers =
        getExportImportCompatibleModifiers<ModifierList, ModifierProps, modifierListSType>(context, format);

    if (compatibleModifiers.empty())
        TCU_FAIL("Expected non-empty list of compatible modifiers for the given format");

    std::vector<std::string> loggedLines;
    loggedLines.reserve(compatibleModifiers.size());

    bool noneSupported = true;
    bool fail          = false;

    for (size_t i = 0; i < compatibleModifiers.size(); ++i)
    {
        const auto &modifier         = compatibleModifiers[i];
        const auto formatModifierStr = std::to_string(modifier.drmFormatModifier);

        try
        {
            if (!exportImportMemoryExplicitModifiersWithSuballocationCase(context, queueData, format, modifier))
            {
                loggedLines.push_back("Modifier " + formatModifierStr + " failed: unexpected copy image result");
                fail = true;
            }

            noneSupported = false;
        }
        catch (const tcu::NotSupportedError &e)
        {
            loggedLines.push_back("Modifier " + formatModifierStr + " not supported: " + e.what());
        }
    }

    if (!loggedLines.empty())
    {
        auto &log = context.getTestContext().getLog();
        for (const auto &line : loggedLines)
            log << tcu::TestLog::Message << line << tcu::TestLog::EndMessage;
    }

    if (noneSupported)
    {
        DE_ASSERT(!fail);
        TCU_THROW(NotSupportedError, "None of DRM modifiers for " + de::toString(format) +
                                         " can be used in a suballocated image; check log for details");
    }
    else if (fail)
        TCU_FAIL("Unexpected copy image results; check log for details");

    return tcu::TestStatus::pass("OK; check log for details");
}

// The export/import cases record nothing but copies and barriers, so they are legal on a transfer-only
// family. TRANSFER_QUEUE makes them run on the universal queue plus any dedicated compute and transfer
// families. All copies are whole-subresource at offset (0,0,0), which satisfies minImageTransferGranularity
// both when it is (0,0,0) and when it is a block size, so no per-queue granularity guard is needed.
class QueueRunnerInstance : public MultiQueueRunnerTestInstance
{
public:
    typedef tcu::TestStatus (*Function)(Context &context, const QueueData &queueData, VkFormat format);

    struct Args
    {
        Function func;
        VkFormat format;
    };

    QueueRunnerInstance(Context &context, const Args &args)
        : MultiQueueRunnerTestInstance(context, TRANSFER_QUEUE)
        , m_args(args)
    {
    }

    tcu::TestStatus queuePass(const QueueData &queueData) override
    {
        return m_args.func(m_context, queueData, m_args.format);
    }

private:
    const Args m_args;
};

void addQueueRunnerCase(tcu::TestCaseGroup *group, const std::string &name,
                        FunctionSupport1<VkFormat>::Function checkSupport, QueueRunnerInstance::Function testFunc,
                        VkFormat format)
{
    group->addChild(
        new InstanceFactory1WithSupport<QueueRunnerInstance, QueueRunnerInstance::Args, FunctionSupport1<VkFormat>>(
            group->getTestContext(), name, QueueRunnerInstance::Args{testFunc, format},
            FunctionSupport1<VkFormat>::Args(checkSupport, format)));
}

} // namespace

tcu::TestCaseGroup *createTests(tcu::TestContext &testCtx, const std::string &name)
{
    de::MovePtr<tcu::TestCaseGroup> drmFormatModifiersGroup(new tcu::TestCaseGroup(testCtx, name.c_str()));
    {
        // Check that listing supported modifiers is functional
        de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "list_modifiers"));
        // Check that listing supported modifiers is functional with VK_KHR_format_feature_flags2
        de::MovePtr<tcu::TestCaseGroup> group2(new tcu::TestCaseGroup(testCtx, "list_modifiers_fmt_features2"));

        for (auto format : formats::basicColorFormats)
        {
            // Check that listing supported modifiers is functional
            addFunctionCase(group.get(), getFormatCaseName(format), checkModifiersSupported,
                            listModifiersCase<VkDrmFormatModifierPropertiesListEXT, VkDrmFormatModifierPropertiesEXT,
                                              VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT>,
                            format);
            // Check that listing supported modifiers is functional
            addFunctionCase(group2.get(), getFormatCaseName(format), checkModifiersList2Supported,
                            listModifiersCase<VkDrmFormatModifierPropertiesList2EXT, VkDrmFormatModifierProperties2EXT,
                                              VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_2_EXT>,
                            format);
        }

        drmFormatModifiersGroup->addChild(group.release());
        drmFormatModifiersGroup->addChild(group2.release());
    }

    {
        // Check consistency between both lists.
        de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "list_modifiers_consistency"));

        for (const auto format : formats::basicColorFormats)
            addFunctionCase(group.get(), getFormatCaseName(format), checkModifiersList2Supported,
                            listModifiersConsistency, format);

        drmFormatModifiersGroup->addChild(group.release());
    }

    {
        de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "create_list_modifiers"));
        de::MovePtr<tcu::TestCaseGroup> group2(new tcu::TestCaseGroup(testCtx, "create_list_modifiers_fmt_features2"));

        for (auto format : formats::basicColorFormats)
        {
            // Check that creating images with modifier list is functional
            addFunctionCase(
                group.get(), getFormatCaseName(format), checkModifiersSupported,
                createImageListModifiersCase<VkDrmFormatModifierPropertiesListEXT, VkDrmFormatModifierPropertiesEXT,
                                             VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT>,
                format);
            // Check that creating images with modifier list is functional
            addFunctionCase(
                group2.get(), getFormatCaseName(format), checkModifiersList2Supported,
                createImageListModifiersCase<VkDrmFormatModifierPropertiesList2EXT, VkDrmFormatModifierProperties2EXT,
                                             VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_2_EXT>,
                format);
        }

        drmFormatModifiersGroup->addChild(group.release());
        drmFormatModifiersGroup->addChild(group2.release());
    }

    {
        de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "bound_to_dma_buf"));

        for (auto format : formats::basicColorFormats)
        {
            // Check that creating images with an explicit modifier can be bound to dma_buf
            addFunctionCase(
                group.get(), getFormatCaseName(format), checkModifiersSupported,
                createAndBoundImageToDmaBufCase<VkDrmFormatModifierPropertiesListEXT, VkDrmFormatModifierPropertiesEXT,
                                                VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT>,
                format);
        }

        drmFormatModifiersGroup->addChild(group.release());
    }

    {
        de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "create_explicit_modifier"));
        de::MovePtr<tcu::TestCaseGroup> group2(
            new tcu::TestCaseGroup(testCtx, "create_explicit_modifier_fmt_features2"));

        for (auto format : formats::basicColorFormats)
        {
            // Check that creating images with an explicit modifier is functional
            addFunctionCase(
                group.get(), getFormatCaseName(format), checkModifiersSupported,
                createImageModifierExplicitCase<VkDrmFormatModifierPropertiesListEXT, VkDrmFormatModifierPropertiesEXT,
                                                VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT>,
                format);
            // Check that creating images with an explicit modifier is functional
            addFunctionCase(
                group2.get(), getFormatCaseName(format), checkModifiersList2Supported,
                createImageModifierExplicitCase<VkDrmFormatModifierPropertiesList2EXT,
                                                VkDrmFormatModifierProperties2EXT,
                                                VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_2_EXT>,
                format);
        }

        drmFormatModifiersGroup->addChild(group.release());
        drmFormatModifiersGroup->addChild(group2.release());
    }

    {
        de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "export_import"));
        de::MovePtr<tcu::TestCaseGroup> group2(new tcu::TestCaseGroup(testCtx, "export_import_fmt_features2"));

        for (auto format : formats::basicColorFormats)
        {
            // Test exporting/importing images with modifiers
            addQueueRunnerCase(
                group.get(), getFormatCaseName(format),
                checkExportImportExtensions<VkDrmFormatModifierPropertiesListEXT, VkDrmFormatModifierPropertiesEXT,
                                            VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT>,
                exportImportMemoryExplicitModifiersCase<VkDrmFormatModifierPropertiesListEXT,
                                                        VkDrmFormatModifierPropertiesEXT,
                                                        VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT>,
                format);
            // Test exporting/importing images with modifiers
            addQueueRunnerCase(
                group2.get(), getFormatCaseName(format),
                checkExportImportExtensions<VkDrmFormatModifierPropertiesList2EXT, VkDrmFormatModifierProperties2EXT,
                                            VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_2_EXT>,
                exportImportMemoryExplicitModifiersCase<VkDrmFormatModifierPropertiesList2EXT,
                                                        VkDrmFormatModifierProperties2EXT,
                                                        VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_2_EXT>,
                format);
        }

        drmFormatModifiersGroup->addChild(group.release());
        drmFormatModifiersGroup->addChild(group2.release());
    }

    {
        de::MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(testCtx, "export_import_with_suballoc"));
        de::MovePtr<tcu::TestCaseGroup> group2(
            new tcu::TestCaseGroup(testCtx, "export_import_fmt_features2_with_suballoc"));

        for (auto format : formats::basicColorFormats)
        {
            // Test exporting/importing images with modifiers
            addQueueRunnerCase(
                group.get(), getFormatCaseName(format),
                checkExportImportExtensions<VkDrmFormatModifierPropertiesListEXT, VkDrmFormatModifierPropertiesEXT,
                                            VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT>,
                exportImportMemoryExplicitModifiersWithSuballocationCase<
                    VkDrmFormatModifierPropertiesListEXT, VkDrmFormatModifierPropertiesEXT,
                    VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT>,
                format);
            // Test exporting/importing images with modifiers
            addQueueRunnerCase(
                group2.get(), getFormatCaseName(format),
                checkExportImportExtensions<VkDrmFormatModifierPropertiesList2EXT, VkDrmFormatModifierProperties2EXT,
                                            VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_2_EXT>,
                exportImportMemoryExplicitModifiersWithSuballocationCase<
                    VkDrmFormatModifierPropertiesList2EXT, VkDrmFormatModifierProperties2EXT,
                    VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_2_EXT>,
                format);
        }

        drmFormatModifiersGroup->addChild(group.release());
        drmFormatModifiersGroup->addChild(group2.release());
    }

    return drmFormatModifiersGroup.release();
}

} // namespace modifiers
} // namespace vkt
