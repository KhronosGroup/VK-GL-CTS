/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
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
 * \brief Shader Object Test Case Utilities
 *//*--------------------------------------------------------------------*/

#include "vkShaderObjectUtil.hpp"
#include "vkQueryUtil.hpp"

#include "deSTLUtil.hpp"

namespace vk
{

#ifndef CTS_USES_VULKANSC
Move<VkShaderEXT> createShader(const DeviceInterface &vk, VkDevice device,
                               const vk::VkShaderCreateInfoEXT &shaderCreateInfo)
{
    VkShaderEXT object;
    VK_CHECK(vk.createShadersEXT(device, 1u, &shaderCreateInfo, nullptr, &object));
    return Move<VkShaderEXT>(check<VkShaderEXT>(object), Deleter<VkShaderEXT>(vk, device, nullptr));
}

std::vector<Move<VkShaderEXT>> createShaders(const DeviceInterface &vk, VkDevice device,
                                             const std::vector<VkShaderCreateInfoEXT> &createInfos)
{
    std::vector<VkShaderEXT> handles(createInfos.size(), VK_NULL_HANDLE);
    const auto result = vk.createShadersEXT(device, de::sizeU32(createInfos), de::dataOrNull(createInfos), nullptr,
                                            de::dataOrNull(handles));

    // Wrap the handles before checking the result, so any shader created before a failure is destroyed. Handles may
    // be null on failure, and VK_CHECK reports the error after that.
    std::vector<Move<VkShaderEXT>> shaders;
    shaders.reserve(handles.size());
    for (const auto handle : handles)
        shaders.emplace_back(allowNull<VkShaderEXT>(handle), Deleter<VkShaderEXT>(vk, device, nullptr));

    VK_CHECK(result);
    for (const auto &shader : shaders)
        TCU_CHECK_MSG(shader.get() != VK_NULL_HANDLE, "vkCreateShadersEXT succeeded but returned a null handle");

    return shaders;
}

std::vector<std::string> removeUnsupportedShaderObjectExtensions(const vk::InstanceInterface &vki,
                                                                 const vk::VkPhysicalDevice physicalDevice,
                                                                 const std::vector<std::string> &deviceExtensions)
{
    std::vector<std::string> extensions = deviceExtensions;

    const auto extensionProperties = vk::enumerateDeviceExtensionProperties(vki, physicalDevice, nullptr);

    uint32_t discardRectanglesVersion = 0;
    uint32_t scissorExclusiveVersion  = 0;
    for (const auto &extProp : extensionProperties)
    {
        if (strcmp(extProp.extensionName, "VK_EXT_discard_rectangles") == 0)
            discardRectanglesVersion = extProp.specVersion;

        if (strcmp(extProp.extensionName, "VK_NV_scissor_exclusive") == 0)
            scissorExclusiveVersion = extProp.specVersion;
    }

    if (discardRectanglesVersion < 2 &&
        std::find(extensions.begin(), extensions.end(), "VK_EXT_discard_rectangles") != extensions.end())
        extensions.erase(std::remove(extensions.begin(), extensions.end(), "VK_EXT_discard_rectangles"),
                         extensions.end());
    if (scissorExclusiveVersion < 2 &&
        std::find(extensions.begin(), extensions.end(), "VK_NV_scissor_exclusive") != extensions.end())
        extensions.erase(std::remove(extensions.begin(), extensions.end(), "VK_NV_scissor_exclusive"),
                         extensions.end());

    return extensions;
}
#endif

} // namespace vk
