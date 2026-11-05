/*-------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2024 The Khronos Group Inc.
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
 * \brief Vulkan test ContextManager class implementation file.
 *//*--------------------------------------------------------------------*/

#include "vktContextManager.hpp"
#include "vkDeviceFeatures.hpp"
#include "vkRefUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vktCustomInstancesDevices.hpp"
#include "vkDefs.hpp"
#include "tcuTestCase.hpp"
#ifdef CTS_USES_VULKANSC
#include "vkSafetyCriticalUtil.hpp"
#include "vkAppParamsUtil.hpp"
#endif // CTS_USES_VULKANSC

#include <algorithm>
#include <filesystem>
#include <functional>
#include <iostream>
#include <iomanip>
#include <memory>
#include <numeric>
#include <sstream>
#include <tuple>
#include <typeindex>
#include <variant>
#include <vector>
#include <cstring>

namespace vk
{

#define MAKE_FEATURE_IMPL(clazz, enume)  \
    template <>                          \
    FeatureDesc makeFeatureDesc<clazz>() \
    {                                    \
        return FeatureDesc{enume, ""};   \
    }

#define INIT_FEATURE_IMPL(clazz, enume)                                \
    template <>                                                        \
    void initFeatureFromBlob<clazz>(clazz &, const AllFeaturesBlobs &) \
    {                                                                  \
    }

MAKE_FEATURE_IMPL(VkPhysicalDeviceFeatures, VK_STRUCTURE_TYPE_MAX_ENUM)
INIT_FEATURE_IMPL(VkPhysicalDeviceFeatures, VK_STRUCTURE_TYPE_MAX_ENUM)
MAKE_FEATURE_IMPL(VkPhysicalDeviceFeatures2, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
INIT_FEATURE_IMPL(VkPhysicalDeviceFeatures2, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
MAKE_FEATURE_IMPL(VkPhysicalDeviceVulkan11Features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES)
INIT_FEATURE_IMPL(VkPhysicalDeviceVulkan11Features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES)
MAKE_FEATURE_IMPL(VkPhysicalDeviceVulkan12Features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES)
INIT_FEATURE_IMPL(VkPhysicalDeviceVulkan12Features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES)
#ifndef CTS_USES_VULKANSC
MAKE_FEATURE_IMPL(VkPhysicalDeviceVulkan13Features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES)
INIT_FEATURE_IMPL(VkPhysicalDeviceVulkan13Features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES)
MAKE_FEATURE_IMPL(VkPhysicalDeviceVulkan14Features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES)
INIT_FEATURE_IMPL(VkPhysicalDeviceVulkan14Features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES)
#endif

#ifdef CTS_USES_VULKANSC
MAKE_FEATURE_IMPL(VkFaultCallbackInfo, VK_STRUCTURE_TYPE_FAULT_CALLBACK_INFO)
INIT_FEATURE_IMPL(VkFaultCallbackInfo, VK_STRUCTURE_TYPE_FAULT_CALLBACK_INFO)
MAKE_FEATURE_IMPL(VkPhysicalDeviceVulkanSC10Features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_SC_1_0_FEATURES)
INIT_FEATURE_IMPL(VkPhysicalDeviceVulkanSC10Features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_SC_1_0_FEATURES)
MAKE_FEATURE_IMPL(VkDeviceObjectReservationCreateInfo, VK_STRUCTURE_TYPE_DEVICE_OBJECT_RESERVATION_CREATE_INFO)
INIT_FEATURE_IMPL(VkDeviceObjectReservationCreateInfo, VK_STRUCTURE_TYPE_DEVICE_OBJECT_RESERVATION_CREATE_INFO)
#endif

} // namespace vk

namespace vkt
{
using namespace vk;
namespace fs = std::filesystem;

namespace
{

using Comparer = std::function<bool(vk::VkStructureType, vk::VkStructureType, uint32_t, const void *, bool)>;

void traverseFeatures(const DevCaps::Features &features,
                      VkStructureType breakType,     // sType to searching for, it is first parameter of doContinue
                      Comparer doContinue = nullptr) // if lhs == rhs return false to break looking for
{
    bool continueFlag = true;

    if (doContinue)
    {
        for (uint32_t i = 0u; continueFlag && i < features.size(); ++i)
        {
            const VkStructureType sType = features[i]->getFeatureDesc().sType;
            continueFlag =
                doContinue(breakType, sType, i, features[i]->getFeatureTypeRaw(), sType != VK_STRUCTURE_TYPE_MAX_ENUM);
        }
    }
}

void freeFeatures(DevCaps::Features *features, bool free)
{
    for (FeatureStructWrapperBase *feature : *features)
        delete feature;
    features->clear();
    if (free)
    {
        delete features;
    }
}

std::unique_ptr<DevCaps::Features, std::function<void(DevCaps::Features *)>> chainFeatures(
    const DevCaps::Features &features, void **head)
{
    DE_ASSERT(head);
    std::unique_ptr<DevCaps::Features, std::function<void(DevCaps::Features *)>> chain(
        new DevCaps::Features(features.size()), std::bind(&freeFeatures, std::placeholders::_1, true));
    for (uint32_t i = 0u; i < features.size(); ++i)
    {
        DevCaps::Features::value_type clone = features[i]->clone();
        void **ppNext                       = clone->getFeatureTypeNext();
        if (ppNext != nullptr)
        {
            *head = clone->getFeatureTypeRaw();
            head  = ppNext;
        }
        chain->at(i) = clone;
    }
    return chain;
}

} // unnamed namespace

DevCaps::DevCaps(const std::string &id_, const ContextManager *mgr, tcu::TestContext &testContext)
    : m_extensions()
    , m_extensionsRef(mgr->getDeviceExtensions())
    , m_contextManager(mgr)
    , m_features()
    , m_queueCreateInfos()
    , m_hasInheritedExtensions(false) // don't add all extensions that are available on the device
    , m_testContext(testContext)
    , m_allocatorParams(tcu::Nothing)
    , m_callCheckSupport(true)
    , m_shouldRecreateDeviceOnTestEnter(false)
    , m_shouldRemoveDeviceOnTestExit(false)
    , id(id_)
{
    reset();
}

DevCaps::DevCaps(const DevCaps &caps)
    : m_extensions(caps.m_extensions)
    , m_extensionsRef(caps.m_hasInheritedExtensions ? caps.m_extensionsRef.extensions : m_extensions)
    , m_contextManager(caps.m_contextManager)
    , m_features()
    , m_queueCreateInfos(caps.m_queueCreateInfos)
    , m_hasInheritedExtensions(caps.m_hasInheritedExtensions)
    , m_testContext(caps.m_testContext)
    , m_allocatorParams(caps.m_allocatorParams)
    , m_callCheckSupport(true)
    , m_shouldRecreateDeviceOnTestEnter(false)
    , m_shouldRemoveDeviceOnTestExit(false)
    , id(caps.id)
{
    m_features.resize(caps.m_features.size());
    for (uint32_t i = 0u; i < m_features.size(); ++i)
    {
        m_features[i] = caps.m_features[i]->clone();
    }
}

DevCaps::DevCaps(DevCaps &&caps) noexcept
    : m_extensions(std::move(caps.m_extensions))
    , m_extensionsRef(caps.m_hasInheritedExtensions ? caps.m_extensionsRef.extensions : m_extensions)
    , m_contextManager(caps.m_contextManager)
    , m_features(std::move(caps.m_features))
    , m_queueCreateInfos(std::move(caps.m_queueCreateInfos))
    , m_hasInheritedExtensions(caps.m_hasInheritedExtensions)
    , m_testContext(caps.m_testContext)
    , m_allocatorParams(caps.m_allocatorParams)
    , m_callCheckSupport(true)
    , m_shouldRecreateDeviceOnTestEnter(false)
    , m_shouldRemoveDeviceOnTestExit(false)
    , id(caps.id)
{
}

DevCaps::~DevCaps()
{
    freeFeatures(&m_features, false);
}

void DevCaps::RuntimeData_::verify() const
{
}

const ContextManager &DevCaps::getContextManager() const
{
    return *m_contextManager;
}

const DevCaps::strings &DevCaps::getPhysicalDeviceExtensions() const
{
    return m_extensionsRef.extensions;
}

const std::vector<DevCaps::QueueCreateInfo> &DevCaps::getQueueCreateInfos() const
{
    return m_queueCreateInfos;
}

bool DevCaps::addExtension(std::string &&extension, bool checkIfInCore)
{
    // check if extension is in core and there is no need to add it
    if (checkIfInCore)
    {
        const uint32_t usedApiVersion = m_contextManager->getUsedApiVersion();
        if (isCoreDeviceExtension(usedApiVersion, extension))
            return true;
    }

    // check if extension is available on the device
    auto &exts = m_contextManager->getDeviceExtensions();
    if (exts.end() == std::find(exts.begin(), exts.end(), extension))
        return false;

    m_extensions.push_back(std::move(extension));

    // if DevCap were configured to include all available extensions,
    // switch it to mode with list of added extensions
    if (m_hasInheritedExtensions)
        setOwnExtensions();

    return true;
}

bool DevCaps::addExtension(const std::string &extension, bool checkIfInCore)
{
    // check if extension is in core and there is no need to add it
    if (checkIfInCore)
    {
        const uint32_t usedApiVersion = m_contextManager->getUsedApiVersion();
        if (isCoreDeviceExtension(usedApiVersion, extension))
            return true;
    }

    // check if extension is available on the device
    auto &exts = m_contextManager->getDeviceExtensions();
    if (exts.end() == std::find(exts.begin(), exts.end(), extension))
        return false;

    m_extensions.push_back(extension);

    // if DevCap were configured to include all available extensions,
    // switch it to mode with list of added extensions
    if (m_hasInheritedExtensions)
        setOwnExtensions();

    return true;
}

void DevCaps::setInheritedExtensions()
{
    m_extensions.clear();
    new (&m_extensionsRef) ExtensionsRef(m_contextManager->getDeviceExtensions());
    m_hasInheritedExtensions = true;
}

void DevCaps::setOwnExtensions()
{
    new (&m_extensionsRef) ExtensionsRef(m_extensions);
    m_hasInheritedExtensions = false;
}

bool DevCaps::hasInheritedExtensions() const
{
    return m_hasInheritedExtensions;
}

void DevCaps::reset()
{
    m_extensions.clear();
    new (&m_extensionsRef) ExtensionsRef(m_contextManager->getDeviceExtensions());
    m_features.clear();
    setOwnExtensions();

    const auto &vki            = m_contextManager->getInstanceInterface();
    const auto physDev         = m_contextManager->getPhysicalDevice();
    VkQueueFlags requiredFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    try
    {
        findQueueFamilyIndexWithCaps(vki, physDev, requiredFlags);
    }
    catch (const tcu::NotSupportedError &)
    {
        requiredFlags = VK_QUEUE_COMPUTE_BIT;
    }
    resetQueues({{requiredFlags, 0, 1u, 1.0f}});
}

void DevCaps::resetQueuesForMultiQueueRunner(QueueCapabilities caps)
{
    const auto &vki    = m_contextManager->getInstanceInterface();
    const auto physDev = m_contextManager->getPhysicalDevice();

    if (caps == COMPUTE_QUEUE)
    {
        bool hasUniversal        = false;
        bool hasDedicatedCompute = false;

        try
        {
            findQueueFamilyIndexWithCaps(vki, physDev, VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT);
            hasUniversal = true;
            try
            {
                findQueueFamilyIndexWithCaps(vki, physDev, VK_QUEUE_COMPUTE_BIT, VK_QUEUE_GRAPHICS_BIT);
                hasDedicatedCompute = true;
            }
            catch (const tcu::NotSupportedError &)
            {
            }
        }
        catch (const tcu::NotSupportedError &)
        {
        }

        if (hasUniversal && hasDedicatedCompute)
        {
            QueueCreateInfo infos[]{
                {VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT, 0, 1u, 1.0f},
                {VK_QUEUE_COMPUTE_BIT, VK_QUEUE_GRAPHICS_BIT, 1u, 1.0f},
            };
            resetQueues(infos);
        }
        else if (hasUniversal)
        {
            resetQueues({{VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT, 0, 1u, 1.0f}});
        }
        else
        {
            resetQueues({{VK_QUEUE_COMPUTE_BIT, 0, 1u, 1.0f}});
        }
    }
    else if (caps == TRANSFER_QUEUE)
    {
        bool hasUniversal         = false;
        bool hasDedicatedCompute  = false;
        bool hasDedicatedTransfer = false;

        try
        {
            findQueueFamilyIndexWithCaps(vki, physDev, VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT);
            hasUniversal = true;
        }
        catch (const tcu::NotSupportedError &)
        {
        }

        if (hasUniversal)
        {
            try
            {
                findQueueFamilyIndexWithCaps(vki, physDev, VK_QUEUE_COMPUTE_BIT, VK_QUEUE_GRAPHICS_BIT);
                hasDedicatedCompute = true;
            }
            catch (const tcu::NotSupportedError &)
            {
            }
        }

        try
        {
            findQueueFamilyIndexWithCaps(vki, physDev, VK_QUEUE_TRANSFER_BIT, getTransferOnlyExcludedCaps());
            hasDedicatedTransfer = true;
        }
        catch (const tcu::NotSupportedError &)
        {
        }

        std::vector<QueueCreateInfo> infos;
        if (hasUniversal)
            infos.push_back({VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT, 0, 1u, 1.0f});
        else
            infos.push_back({VK_QUEUE_COMPUTE_BIT, 0, 1u, 1.0f}); // compute-only hardware fallback
        if (hasDedicatedCompute)
            infos.push_back({VK_QUEUE_COMPUTE_BIT, VK_QUEUE_GRAPHICS_BIT, 1u, 1.0f});
        if (hasDedicatedTransfer)
            infos.push_back({VK_QUEUE_TRANSFER_BIT, getTransferOnlyExcludedCaps(), 1u, 1.0f});
        resetQueues(infos);
    }
    else if (caps == GRAPHICS_QUEUE)
    {
        resetQueues({{VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT, 0, 1u, 1.0f}});
    }
}

template <class Stream>
Stream &printPhysicalDeviceFeatures(const VkPhysicalDeviceFeatures &features, Stream &str, uint32_t indent);
template <class Stream>
Stream &printDeviceCreateInfo(Stream &str, const VkDeviceCreateInfo &createInfo);

bool DevCaps::addUpdateFeature(vk::VkStructureType sType, void *pExpected, const void *pSource, uint32_t featureSize,
                               Caller &caller)
{
    const bool isVkPhysicalDeviceFeatures10 = (VK_STRUCTURE_TYPE_MAX_ENUM == sType);

    if (pExpected)
    {
        fillFeatureFromInstance(pExpected, isVkPhysicalDeviceFeatures10);

        if (caller.compareExchange(pExpected, nullptr))
        {
            void *fi = getFeatureInfo(sType, m_features);
            if (fi)
            {
                caller.compareExchange(pExpected, fi);
            }
            else
            {
                void *pNewFeature = caller.addFeature();
                DE_ASSERT(pNewFeature); // Should never happen
                caller.compareExchange(pExpected, pNewFeature);
            }
            return true;
        }
    }
    else
    {
        void *fi = getFeatureInfo(sType, m_features);
        if (fi)
        {
            if (nullptr == pSource)
                fillFeatureFromInstance(fi, isVkPhysicalDeviceFeatures10);
            else
                std::memcpy(fi, pSource, size_t(featureSize));
        }
        else
        {
            void *pNewFeature = caller.addFeature();
            DE_ASSERT(pNewFeature); // Should never happen
            if (nullptr == pSource)
                fillFeatureFromInstance(pNewFeature, isVkPhysicalDeviceFeatures10);
            else
                std::memcpy(pNewFeature, pSource, size_t(featureSize));
        }
        return true;
    }

    return false;
}

void DevCaps::fillFeatureFromInstance(void *pNext, bool isVkPhysicalDeviceFeatures10) const
{
    if (isVkPhysicalDeviceFeatures10)
        m_contextManager->getInstanceInterface().getPhysicalDeviceFeatures(
            m_contextManager->getPhysicalDevice(), reinterpret_cast<vk::VkPhysicalDeviceFeatures *>(pNext));
    else
    {
        vk::VkPhysicalDeviceFeatures2 f2 = initVulkanStructure(pNext);
        m_contextManager->getInstanceInterface().getPhysicalDeviceFeatures2(m_contextManager->getPhysicalDevice(), &f2);
    }
}

void DevCaps::verifyFeature(vk::VkStructureType sType, bool checkRuntimeApiVersion) const
{
    // method that identifies scenarios where a feature from a blob is added followed
    // by the addition of the corresponding feature structure from the blob;
    // the reverse sequence is also detected

    const std::map<uint32_t, std::vector<vk::VkStructureType>> apiToBlob{
#ifdef CTS_USES_VULKANSC
        {VKSC_API_VERSION_1_0,
         {vk::VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
          vk::VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
          vk::VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_SC_1_0_FEATURES}}
#else
        {VK_API_VERSION_1_1, {vk::VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES}},
        {VK_API_VERSION_1_2, {vk::VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES}},
        {VK_API_VERSION_1_3, {vk::VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES}},
        {VK_API_VERSION_1_4, {vk::VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES}},
#endif
    };
    const uint32_t newFeatureBlobVersion = vk::DeviceFeatures::getBlobFeatureVersion(sType);
    const bool newFeatureIsBlob          = newFeatureBlobVersion == 0u;
    auto blobToApi                       = [&](vk::VkStructureType blob) -> uint32_t
    {
        for (const auto &items : apiToBlob)
        {
            for (const auto &item : items.second)
            {
                if (item == blob)
                    return items.first;
            }
        }
        return 0u;
    };
    // Ask which features this specific blob absorbed. Looking the blob up by API version instead
    // would over-match under Vulkan SC, where all promoted features share one API version and every
    // blob would therefore appear to contain every promoted feature.
    const std::set<vk::VkStructureType> blobFeatures(
        newFeatureIsBlob ? vk::DeviceFeatures::getBlobStructFeatures(sType) : std::set<vk::VkStructureType>());

    // The blobs that absorbed the feature being added - normally exactly one.
    auto blobsContainingFeature = [&](vk::VkStructureType feature) -> std::vector<vk::VkStructureType>
    {
        std::vector<vk::VkStructureType> blobs;
        for (const auto &items : apiToBlob)
            for (const auto &blob : items.second)
            {
                const auto absorbed = vk::DeviceFeatures::getBlobStructFeatures(blob);
                if (absorbed.find(feature) != absorbed.end())
                    blobs.push_back(blob);
            }
        return blobs;
    };

    enum class Status
    {
        Ok,
        AlreadyExists,
        WrongApiVersion,
        BlobInFeatures,
        FeatureInBlob
    };
    auto StatusToText = [](const Status &st) -> const char *
    {
        switch (st)
        {
        case Status::Ok:
            return "Ok";
        case Status::AlreadyExists:
            return "AlreadyExists";
        case Status::WrongApiVersion:
            return "WrongApiVersion";
        case Status::BlobInFeatures:
            return "BlobInFeatures";
        case Status::FeatureInBlob:
            return "FeatureInBlob";
        }
        return "<unknown>";
    };
    Status status                            = Status::Ok;
    vk::VkStructureType existenFeatureInBlob = vk::VK_STRUCTURE_TYPE_MAX_ENUM;

    auto featureInBlob = [&](vk::VkStructureType, vk::VkStructureType existing, uint32_t, const void *, bool) -> bool
    {
        if (auto i = blobFeatures.find(existing); i != blobFeatures.end())
        {
            existenFeatureInBlob = *i;
            status               = Status::FeatureInBlob;
            return false;
        }
        return true;
    };

    auto blobInFeatures = [&](vk::VkStructureType blob, vk::VkStructureType existing, uint32_t, const void *,
                              bool) -> bool
    {
        if (blob == existing)
        {
            status = Status::BlobInFeatures;
            return false;
        }
        return true;
    };

    auto maybeWrongApiVersion = [&]() -> void
    {
        const uint32_t runApiVersion = m_contextManager->getUsedApiVersion();
        if (const uint32_t minApiVersion = newFeatureIsBlob ? blobToApi(sType) : newFeatureBlobVersion;
            minApiVersion < runApiVersion)
        {
            status = Status::WrongApiVersion;
        }
    };

    auto alreadyExists = [&](vk::VkStructureType insert, vk::VkStructureType existing, uint32_t, const void *,
                             bool) -> bool
    {
        if (insert == existing)
        {
            if (false == checkRuntimeApiVersion)
                status = Status::AlreadyExists;
            else
                maybeWrongApiVersion();
            return false;
        }
        return true;
    };

    traverseFeatures(m_features, sType, alreadyExists);

    if (newFeatureIsBlob && Status::Ok == status)
    {
        traverseFeatures(m_features, sType, featureInBlob);
    }
    else if (Status::Ok == status)
    {
        const std::vector<vk::VkStructureType> blobs = blobsContainingFeature(sType);
        DE_ASSERT(!blobs.empty());
        for (const auto &item : blobs)
        {
            traverseFeatures(m_features, item, blobInFeatures);
        }
    }

    if (Status::Ok != status)
    {
        TCU_THROW(NotSupportedError, StatusToText(status));
    }
}

void *DevCaps::getFeatureInfo(VkStructureType sType, const Features_ &others) const
{
    for (FeatureStructWrapperBase *feature : others)
    {
        if (feature->getFeatureDesc().sType == sType)
            return feature->getFeatureTypeRaw();
    }
    return nullptr;
}

void DevCaps::updateDeviceCreateInfo(vk::VkDeviceCreateInfo &createInfo, VkPhysicalDeviceFeatures2 *opt, Features &aux,
                                     void *pNext) const
{
    void *fi10        = getFeatureInfo(VK_STRUCTURE_TYPE_MAX_ENUM, aux);
    const bool hasF10 = fi10 != nullptr;

    void *fi11        = getFeatureInfo(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, aux);
    const bool hasF11 = fi11 != nullptr;

    // Handle the special case involving VkPhysicalDeviceFeatures, which lacks an sType,
    // and VkPhysicalDeviceFeatures2, which encapsulates VkPhysicalDeviceFeatures.
    // If both structures are added in DevCaps, then this code merges their features.

    if (hasF10)
    {
        VkPhysicalDeviceFeatures2 *pf2 = hasF11 ? reinterpret_cast<VkPhysicalDeviceFeatures2 *>(fi11) : opt;
        const VkBool32 *src            = reinterpret_cast<const VkBool32 *>(fi10);
        VkBool32 *dst                  = reinterpret_cast<VkBool32 *>(&pf2->features);
        const uint32_t N               = uint32_t(sizeof(VkPhysicalDeviceFeatures) / sizeof(VkBool32));
        for (uint32_t i = 0u; i < N; ++i)
        {
            // UNASSIGNED-GeneralParameterError-UnrecognizedBool32
            // Applications MUST not pass any other values than VK_TRUE or VK_FALSE
            // into a Vulkan implementation where a VkBool32 is expected.

            // rewrite VkPysicalDeviceFeature2 struct content
            if (dst[i])
                dst[i] = VK_TRUE;

            // merge VkPysicalDeviceFeature struct content
            if (src[i])
                dst[i] = VK_TRUE;
        }
    }

    createInfo.pNext            = hasF11 ? pNext : static_cast<void *>(opt);
    opt->pNext                  = hasF11 ? nullptr : pNext;
    createInfo.pEnabledFeatures = nullptr;
}

void DevCaps::resetQueues(const QueueCreateInfo_ *pInfos, uint32_t infoCount)
{
    m_queueCreateInfos.resize(infoCount);
    for (uint32_t i = 0u; i < infoCount; ++i)
        m_queueCreateInfos[i] = pInfos[i];
}

de::SharedPtr<ContextManager> ContextManager::create(const vk::PlatformInterface &vkPlatform,
                                                     const tcu::CommandLine &commandLine,
                                                     de::SharedPtr<vk::ResourceInterface> resourceInterface,
                                                     int maxCustomDevices, const InstCaps &icaps)
{
    DE_ASSERT(maxCustomDevices > 0);
    return de::SharedPtr<ContextManager>(
        new ContextManager(vkPlatform, commandLine, resourceInterface, maxCustomDevices, icaps));
}

ContextManager::ContextManager(const PlatformInterface &vkPlatform, const tcu::CommandLine &commandLine,
                               [[maybe_unused]] de::SharedPtr<vk::ResourceInterface> resourceInterface,
                               int maxCustomDevices, const InstCaps &icaps)
    : ContextManager(vkPlatform, commandLine, resourceInterface, maxCustomDevices, icaps, {})
{
}

void ContextManager::keepMaxCustomDeviceCount(int additionalDevicesToBeCreated)
{
    DE_ASSERT(m_maxCustomDevices >= additionalDevicesToBeCreated);
    auto isDef        = [](const Item &item) { return item.first->isDefaultContext(); };
    auto def          = std::find_if(m_contexts.begin(), m_contexts.end(), isDef);
    const bool hasDef = m_contexts.end() != def;

    while (m_contexts.size() >= uint32_t(m_maxCustomDevices + (hasDef ? 1 : 0)) + additionalDevicesToBeCreated)
    {
        auto beg = m_contexts.begin();
        def      = std::find_if(beg, m_contexts.end(), isDef);
        auto rem = (def != beg) ? beg : std::next(def);
        m_contexts.erase(rem);
    }
}

InstCaps::InstCaps(const PlatformInterface &vkPlatform) : InstCaps(vkPlatform, InstCaps::DefInstId, nullptr, nullptr)
{
}

bool InstCaps::addExtension(const std::string &extension)
{
    if (isInstanceExtensionSupported(usedInstanceVersion, coreExtensions, extension))
    {
        m_extensions.push_back(extension);
        return true;
    }
    return false;
}

std::vector<std::string> InstCaps::getExtensions() const
{
    std::vector<std::string> exts(coreExtensions);
    exts.insert(exts.end(), m_extensions.begin(), m_extensions.end());
    return exts;
}

bool InstCaps::shouldRemoveInstanceOnTestExit() const
{
    return m_shouldRemoveInstanceOnTestExit;
}

void InstCaps::shouldRemoveInstanceOnTestExit(bool should)
{
    m_shouldRemoveInstanceOnTestExit = should;
}

void InstCaps::setDestroyAllDevices(bool all, bool includeDefaultDevice)
{
    m_destroyAllDevices.first  = all;
    m_destroyAllDevices.second = includeDefaultDevice;
}

std::pair<bool, bool> InstCaps::getDestroyAllDevices() const
{
    return m_destroyAllDevices;
}

vk::VkPhysicalDevice InstCaps::selectDevice(const InstanceInterface &vki, VkInstance instance,
                                            const tcu::CommandLine &cmdLine, VkPhysicalDevice suggestedDevice) const
{
    const VkPhysicalDevice dev = m_testCase ? m_testCase->selectPhysicalDevice(vki, instance, cmdLine) : VK_NULL_HANDLE;
    return (dev != VK_NULL_HANDLE) ? dev : suggestedDevice;
}

de::SharedPtr<ContextManager> ContextManager::findCustomManager(vkt::TestCase *testCase,
                                                                de::SharedPtr<ContextManager> defaultContextManager,
                                                                const InstCaps *hintCaps)
{
    const std::string instCapsId = testCase->getInstanceCapabilitiesId();
#ifdef CTS_USES_VULKANSC
    // As some Vulkan SC implementations have a limitation of one logical device per instance
    // we have to create a custom instance even if only the device capabilities are non-default
    // ones as that will later result in custom device creation
    const std::string devCapsId = testCase->getRequiredCapabilitiesId();
    if (instCapsId != InstCaps::DefInstId || devCapsId != DevCaps::DefDevId)
#else
    if (instCapsId != InstCaps::DefInstId)
#endif // CTS_USES_VULKANSC
    {
        for (auto mgr : m_customManagers)
        {
            if (mgr->id == instCapsId)
                return mgr;
        }

        const PlatformInterface &platformInterface         = defaultContextManager->getPlatformInterface();
        const tcu::CommandLine &commandLine                = defaultContextManager->getCommandLine();
        de::SharedPtr<ResourceInterface> resourceInterface = defaultContextManager->getResourceInterface();
        const int maxCustomDevices                         = defaultContextManager->getMaxCustomDevices();

        de::SharedPtr<ContextManager> customContextManager;

        // Validate against maxCustomDevices before creating the new context manager otherwise we would violate the upper bound
        if (m_customManagers.size() > static_cast<decltype(m_customManagers.size())>(maxCustomDevices))
            m_customManagers.pop_front();

#ifdef CTS_USES_VULKANSC
        // If we have to create a separate context due to having to create a custom device then create
        // the instance with the default capabilities
        if (instCapsId == InstCaps::DefInstId)
        {
            const InstCaps defaultInstCaps(platformInterface, InstCaps::DefInstId, nullptr, nullptr);
            customContextManager = ContextManager::create(platformInterface, commandLine, resourceInterface,
                                                          maxCustomDevices, defaultInstCaps);
        }
        else
#endif // CTS_USES_VULKANSC
        {
            InstCaps icaps(platformInterface, instCapsId, testCase, hintCaps);
            testCase->initInstanceCapabilities(icaps);
            customContextManager =
                ContextManager::create(platformInterface, commandLine, resourceInterface, maxCustomDevices, icaps);
        }

        m_customManagers.push_back(customContextManager);

        return customContextManager;
    }

    return defaultContextManager;
}

de::SharedPtr<Context> ContextManager::createDefaultDevice(de::SharedPtr<ContextManager> owner,
                                                           vk::BinaryCollection &programs,
                                                           tcu::TestContext &testContext, bool *alreadyExists)

{
    if (alreadyExists)
    {
        *alreadyExists = true;
    }
    auto isDef = [](const Item &item) { return item.first->isDefaultContext(); };
    auto def   = std::find_if(owner->m_contexts.begin(), owner->m_contexts.end(), isDef);
    if (owner->m_contexts.end() == def)
    {
        de::SharedPtr<DevCaps> caps(new DevCaps(DevCaps::DefDevId, this, testContext));
        de::SharedPtr<DevCaps::RuntimeData> runtimeData(new DevCaps::RuntimeData(*caps));
        de::SharedPtr<Context> ctx(new Context(testContext, m_platformInterface, programs, owner,
                                               vk::Move<vk::VkDevice>(), caps->id, runtimeData,
                                               &getDeviceExtensions()));
        owner->m_contexts.emplace_back(std::make_pair(ctx, caps));
        def = std::find_if(owner->m_contexts.begin(), owner->m_contexts.end(), isDef);
        if (alreadyExists)
        {
            *alreadyExists = false;
        }
    }

    DE_ASSERT(owner->m_contexts.end() != def);

    return def->first;
}

de::SharedPtr<Context> ContextManager::findContext(
    de::SharedPtr<ContextManager> self, TestCase *testCase, de::SharedPtr<Context> &outTestContext,
    de::SharedPtr<ContextManager> defaultManager, vk::BinaryCollection &programs,
    std::function<void(de::SharedPtr<Context>, bool)> onBeforeRunTestCase)
{
    bool alreadyExists = false;
    de::SharedPtr<Context> fallbackContext;

    tcu::TestContext &testContext = testCase->getTestContext();

    auto initDeviceCapabilities = [&](DevCaps &caps) -> void
    {
        try
        {
            testCase->initDeviceCapabilities(caps);
        }
        catch (const tcu::Exception &)
        {
            fallbackContext = {};
            throw;
        }
    };

    try
    {
        // check if context with specified capabilities id already exists
        const auto searchedId = testCase->getRequiredCapabilitiesId();

        // The default ContextManager will never want to destroy its devices,
        // but any other ContextManager may want to, including destroying the
        // default device, by calling InstCaps::setDestroyAllDevices().
        const auto wantsDestroyDevices = getDestroyAllDevices();
        if (wantsDestroyDevices.first)
        {
            destroyAllDevices(wantsDestroyDevices.second);
        }
        else
        {
            for (Item &ctx : m_contexts)
            {
                if (ctx.second->id == searchedId)
                {
                    if (ctx.second->shouldRecreateDeviceOnTestEnter())
                    {
                        destroyDevice(ctx.second->id);
                        break;
                    }

                    fallbackContext = ctx.first;
                    outTestContext  = fallbackContext;
                    onBeforeRunTestCase(fallbackContext, ctx.second->getCallCheckSupport());
                    return fallbackContext;
                }
            }
        }

        if (searchedId == DevCaps::DefDevId)
        {
            outTestContext  = createDefaultDevice(self, programs, testContext, &alreadyExists);
            fallbackContext = outTestContext;
            onBeforeRunTestCase(outTestContext, true);
            return outTestContext;
        }

        de::SharedPtr<DevCaps::RuntimeData> runtimeData(new DevCaps::RuntimeData);
        de::SharedPtr<DevCaps> caps(new DevCaps(searchedId, this, testContext));

        // Default implementation of TestCase::initDeviceCapabilities() throws
        // in order to enforce creation of DefaultDevice.
        initDeviceCapabilities(*caps);

        // If we need to create new device with specified capabilities then
        // also we need to make sure that we dont exceed m_maxCustomDevices limit.
        // This has to be done before actually creating the device otherwise we would
        // violate the upper limit, so we call keepMaxCustomDeviceCount indicating that we
        // plan to create one more additional device
        // Technically, this could still cause going beyond the limit as the default device
        // case is not counted here, but the Vulkan CTS design seem to not care or count
        // them and for the Vulkan SC CTS we anyway force shouldRemoveInstanceOnTestExit as
        // we never want to have excess instance objects kept around or more than one logical
        // device per instance
        keepMaxCustomDeviceCount(1);
        if (vk::Move<vk::VkDevice> dev = createDevice(*caps, *runtimeData); (vk::VkDevice(VK_NULL_HANDLE) != *dev))
        {
            runtimeData->verify();

            de::SharedPtr<Context> ctx(new Context(testContext, m_platformInterface, programs, self, dev, caps->id,
                                                   runtimeData, &caps->getPhysicalDeviceExtensions()));
            fallbackContext = ctx;
            outTestContext  = ctx;
            m_contexts.emplace_back(std::make_pair(ctx, caps));
            onBeforeRunTestCase(ctx, caps->getCallCheckSupport());

            return m_contexts.back().first;
        }
    }
    catch (const tcu::Exception &)
    {
        outTestContext = fallbackContext ? fallbackContext :
                                           createDefaultDevice(defaultManager, programs, testContext, &alreadyExists);
        throw;
    }

    return fallbackContext ? fallbackContext :
                             createDefaultDevice(defaultManager, programs, testContext, &alreadyExists);
}

DevCaps::RuntimeData_::RuntimeData_(const DevCaps &caps)
    : familyToQueueIndices()
    , allocatorCreateParams(caps.m_allocatorParams)
{
    std::vector<float> queuePriorities;
    std::vector<VkDeviceQueueCreateInfo> queueInfos;
    resetQueues(caps, queueInfos, queuePriorities);
}

void DevCaps::RuntimeData_::resetQueues(const DevCaps &caps, std::vector<VkDeviceQueueCreateInfo> &infos,
                                        std::vector<float> &priorities)
{
    const ContextManager &mgr    = caps.getContextManager();
    uint32_t requestedQueueCount = 0;

    const auto &queueCreateInfos = caps.getQueueCreateInfos();
    for (const auto &qci : queueCreateInfos)
        requestedQueueCount += qci.count;

    infos.clear();
    priorities.clear();
    infos.reserve(queueCreateInfos.size());
    priorities.reserve(requestedQueueCount);

    familyToQueueIndices.clear();
    familyToQueueIndices.reserve(requestedQueueCount);

    uint32_t whatever            = 0u;
    uint32_t availableQueueCount = 0u;
    std::multimap<uint32_t, uint32_t> familyToQueueIndicesMap;

    for (const DevCaps::QueueCreateInfo &qci : queueCreateInfos)
    {
        const uint32_t queueFamilyIndex = findQueueFamilyIndexWithCaps(
            mgr.getInstanceInterface(), mgr.getPhysicalDevice(), qci.required, qci.excluded, &availableQueueCount);
        if (qci.count > availableQueueCount)
        {
            std::ostringstream os;
            os << "Requested queue count (" << qci.count << ") exceeds available queue count (" << availableQueueCount
               << "), ";
            os << __func__ << "(requiredCaps=0x" << std::hex << uint32_t(qci.required);
            os << ", excludedCaps=0x" << std::hex << uint32_t(qci.excluded) << ')';
            os.flush();
            TCU_THROW(NotSupportedError, os.str());
        }

        priorities.emplace_back(qci.priority);

        infos.push_back({VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, (VkDeviceQueueCreateFlags)0,
                         queueFamilyIndex, qci.count, &priorities.back()});

        familyToQueueIndicesMap.insert({queueFamilyIndex, whatever++});
        uint32_t queueIndexInFamily = uint32_t(familyToQueueIndicesMap.count(queueFamilyIndex) - 1u);
        familyToQueueIndices.emplace_back(queueFamilyIndex, queueIndexInFamily);
        for (uint32_t p = 1u; p < qci.count; ++p)
        {
            priorities.emplace_back(qci.priority);
            familyToQueueIndices.emplace_back(queueFamilyIndex, queueIndexInFamily++);
        }
    }

    DE_ASSERT(priorities.size() == requestedQueueCount);
    DE_ASSERT(familyToQueueIndices.size() == requestedQueueCount);
}

#ifdef CTS_USES_VULKANSC
Move<VkDevice> ContextManager::createDevice(const DevCaps &caps, DevCaps::RuntimeData &data) const
{
    const tcu::CommandLine &cmdLine                        = getCommandLine();
    const PlatformInterface &vkp                           = getPlatformInterface();
    de::SharedPtr<vk::ResourceInterface> resourceInterface = getResourceInterface();
    const InstanceInterface &vki                           = getInstanceInterface();
    const VkPhysicalDevice physicalDevice                  = getPhysicalDevice();
    const VkInstance instance                              = getInstanceHandle();

    // queues block
    std::vector<float> queuePriorities;
    std::vector<VkDeviceQueueCreateInfo> queueInfos;
    data.resetQueues(caps, queueInfos, queuePriorities);

    // extensions block
    const DevCaps::strings &physExtensions = caps.getPhysicalDeviceExtensions();
    std::vector<const char *> extensions(physExtensions.size());
    std::transform(physExtensions.begin(), physExtensions.end(), extensions.begin(), std::mem_fn(&std::string::c_str));

    // device creation block
    VkDeviceCreateInfo deviceParams = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                                       nullptr, // pNext
                                       (VkDeviceCreateFlags)0,
                                       de::sizeU32(queueInfos),
                                       de::dataOrNull(queueInfos),
                                       0u,
                                       nullptr,
                                       de::sizeU32(extensions),
                                       de::dataOrNull(extensions),
                                       nullptr}; // pEnabledFeatures

    // features block
    DevCaps createCaps(caps);

    // devices created for Vulkan SC must have VkDeviceObjectReservationCreateInfo
    // structure defined in VkDeviceCreateInfo::pNext chain
    VkDeviceObjectReservationCreateInfo dorCI = resourceInterface->getDefaultDeviceObjectReservationCreateInfo();
    const bool hasReservationCreateInfo =
        createCaps.getFeatureInfo(makeFeatureDesc<VkDeviceObjectReservationCreateInfo>().sType,
                                  createCaps.m_features) != nullptr;
    if (hasReservationCreateInfo == false)
        createCaps.addFeature(dorCI);

    VkPipelineCacheCreateInfo pcCI = {
        VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                      // const void* pNext;
        VK_PIPELINE_CACHE_CREATE_READ_ONLY_BIT |
            VK_PIPELINE_CACHE_CREATE_USE_APPLICATION_STORAGE_BIT, // VkPipelineCacheCreateFlags flags;
        0U,                                                       // uintptr_t initialDataSize;
        nullptr                                                   // const void* pInitialData;
    };

    std::vector<VkPipelinePoolSize> poolSizes;
    if (cmdLine.isSubProcess())
    {
        if (hasReservationCreateInfo == false)
        {
            dorCI = resourceInterface->getStatMax();
            createCaps.addFeature(dorCI);
        }

        if (resourceInterface->getCacheDataSize() > 0)
        {
            pcCI.initialDataSize = resourceInterface->getCacheDataSize();
            pcCI.pInitialData    = resourceInterface->getCacheData();
            if (hasReservationCreateInfo == false)
            {
                createCaps.addFeature(&VkDeviceObjectReservationCreateInfo::pipelineCacheCreateInfoCount, 1u);
                createCaps.addFeature(&VkDeviceObjectReservationCreateInfo::pPipelineCacheCreateInfos, &pcCI);
            }
        }

        poolSizes = resourceInterface->getPipelinePoolSizes();
        if (!poolSizes.empty() && (hasReservationCreateInfo == false))
        {
            createCaps.addFeature(&VkDeviceObjectReservationCreateInfo::pipelinePoolSizeCount,
                                  uint32_t(poolSizes.size()));
            createCaps.addFeature(&VkDeviceObjectReservationCreateInfo::pPipelinePoolSizes, poolSizes.data());
        }
    }

    VkPhysicalDeviceVulkanSC10Features sc10Features = createDefaultSC10Features();
    if (false == (createCaps.getFeatureInfo(sc10Features.sType, createCaps.m_features) != nullptr))
        createCaps.addFeature(sc10Features);

    if (cmdLine.isSubProcess() &&
        false == (createCaps.getFeatureInfo(VK_STRUCTURE_TYPE_FAULT_CALLBACK_INFO, createCaps.m_features) != nullptr))
    {
        const VkFaultCallbackInfo faultCallbackInfo{
            VK_STRUCTURE_TYPE_FAULT_CALLBACK_INFO, // VkStructureType sType;
            nullptr,                               // void* pNext;
            0U,                                    // uint32_t faultCount;
            nullptr,                               // VkFaultData* pFaults;
            Context::faultCallbackFunction         // PFN_vkFaultCallbackFunction pfnFaultCallback;
        };
        createCaps.addFeature(faultCallbackInfo);
    }

    void *chain                   = nullptr;
    VkPhysicalDeviceFeatures2 opt = initVulkanStructure();

    auto features = chainFeatures(createCaps.m_features, &chain);

    caps.updateDeviceCreateInfo(deviceParams, &opt, *features, chain);

    std::vector<VkApplicationParametersEXT> appParams;
    if (readApplicationParameters(appParams, cmdLine, false))
    {
        appendStructurePtrToVulkanChain(&deviceParams.pNext, appParams.data());
    }

    print(caps.m_testContext.getLog(), deviceParams);

    return ::createDevice(vkp, instance, vki, physicalDevice, &deviceParams);
}
#else
Move<VkDevice> ContextManager::createDevice(const DevCaps &caps, DevCaps::RuntimeData &data) const
{
    const PlatformInterface &vkp                           = getPlatformInterface();
    de::SharedPtr<vk::ResourceInterface> resourceInterface = getResourceInterface();
    const InstanceInterface &vki                           = getInstanceInterface();
    const VkPhysicalDevice physicalDevice                  = getPhysicalDevice();
    const VkInstance instance                              = getInstanceHandle();

    // queues block
    std::vector<float> queuePriorities;
    std::vector<VkDeviceQueueCreateInfo> queueInfos;
    data.resetQueues(caps, queueInfos, queuePriorities);

    // extensions block
    const DevCaps::strings &physExtensions = caps.getPhysicalDeviceExtensions();
    std::vector<const char *> extensions(physExtensions.size());
    std::transform(physExtensions.begin(), physExtensions.end(), extensions.begin(), std::mem_fn(&std::string::c_str));

    // device creation block
    VkDeviceCreateInfo deviceParams = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                                       nullptr, // pNext
                                       (VkDeviceCreateFlags)0,
                                       de::sizeU32(queueInfos),
                                       de::dataOrNull(queueInfos),
                                       0u,
                                       nullptr,
                                       de::sizeU32(extensions),
                                       de::dataOrNull(extensions),
                                       nullptr}; // pEnabledFeatures

    // features block
    void *chain                   = nullptr;
    VkPhysicalDeviceFeatures2 opt = initVulkanStructure();

    auto features = chainFeatures(caps.m_features, &chain);

    caps.updateDeviceCreateInfo(deviceParams, &opt, *features, chain);

    print(caps.m_testContext.getLog(), deviceParams);

    return vk::createDevice(vkp, instance, vki, physicalDevice, &deviceParams);
}
#endif // CTS_USES_VULKANSC

uint32_t ContextManager::destroyAllDevices(bool includeDefaultDevice)
{
    uint32_t destroyed = 0u;
    for (auto it = m_contexts.begin(); it != m_contexts.end();)
    {
        if (DevCaps::DefDevId == it->second->id)
        {
            if (includeDefaultDevice)
            {
#ifdef CTS_USES_VULKANSC
                getResourceInterface()->resetPipelineCache(it->first->getDevice(), true);
#endif // CTS_USES_VULKANSC
                it = m_contexts.erase(it);
                destroyed += 1u;
            }
            else
            {
                ++it;
            }
        }
        else
        {
#ifdef CTS_USES_VULKANSC
            getResourceInterface()->resetPipelineCache(it->first->getDevice(), true);
#endif // CTS_USES_VULKANSC
            it = m_contexts.erase(it);
            destroyed += 1u;
        }
    }
    return destroyed;
}

bool ContextManager::destroyDevice(const std::string &deviceID)
{
    auto dev = std::find_if(m_contexts.begin(), m_contexts.end(),
                            [&](Item const &item) { return deviceID == item.first->getDeviceID(); });
    if (m_contexts.end() != dev)
    {
#ifdef CTS_USES_VULKANSC
        getResourceInterface()->resetPipelineCache(dev->first->getDevice(), true);
#endif // CTS_USES_VULKANSC
        m_contexts.erase(dev);
        return true;
    }
    return false;
}

std::pair<uint32_t, bool> ContextManager::getDeviceCount() const
{
    uint32_t deviceCount  = 0u;
    bool hasDefaultDevice = false;
    for (auto i = m_contexts.begin(); i != m_contexts.end(); ++i)
    {
        hasDefaultDevice = hasDefaultDevice || i->first->getDeviceID() == DevCaps::DefDevId;
        deviceCount      = deviceCount + 1u;
    }
    return {deviceCount, hasDefaultDevice};
}

uint32_t ContextManager::removeDevicesThatShouldBeRemovedOnTestExit(de::SharedPtr<ContextManager> mgr)
{
    uint32_t removed  = 0u;
    ContextManager *p = mgr ? mgr.get() : this;
    for (auto i = p->m_contexts.begin(); i != p->m_contexts.end();)
    {
        if (i->second->shouldRemoveDeviceOnTestExit())
        {
#ifdef CTS_USES_VULKANSC
            p->getResourceInterface()->resetPipelineCache(i->first->getDevice(), true);
#endif // CTS_USES_VULKANSC
            i       = p->m_contexts.erase(i);
            removed = removed + 1u;
        }
        else
        {
            ++i;
        }
    }
    return removed;
}

uint32_t ContextManager::removeInstancesThatShouldBeRemovedOnTestExit(ContextManager *)
{
    uint32_t removed = 0u;
    for (auto i = m_customManagers.begin(); i != m_customManagers.end();)
    {
        if (i->get()->shouldBeRemovedOnTestExit())
        {
            i->get()->destroyAllDevices(true);
            if (i->get()->getDeviceCount().first == 0u)
            {
                i       = m_customManagers.erase(i);
                removed = removed + 1u;
            }
            else
            {
                ++i;
            }
        }
        else
        {
            ++i;
        }
    }

    return removed;
}

de::SharedPtr<Context> ContextManager::getContextForDevice(const std::string &deviceID) const
{
    for (Item const &ctx : m_contexts)
    {
        if (ctx.second->id == deviceID)
            return ctx.first;
    }
    return {};
}

DevCaps::QueueInfo DevCaps::RuntimeData_::getQueue(const DeviceInterface &di, vk::VkDevice device, uint32_t queueIndex,
                                                   bool isDefaultContext) const
{
    DE_UNREF(isDefaultContext);
    DE_ASSERT(queueIndex < familyToQueueIndices.size());
    const auto [queueFamilyIndex, queueIndexInFamily] = familyToQueueIndices.at(queueIndex);
    DE_ASSERT(queueIndexInFamily < familyToQueueIndices.size());

    DevCaps::QueueInfo info{VK_NULL_HANDLE, queueFamilyIndex};
    di.getDeviceQueue(device, queueFamilyIndex, queueIndexInFamily, &info.queue);

    return info;
}

const DevCaps::AllocatorParams &DevCaps::RuntimeData_::getAllocatorCreateParams() const
{
    return allocatorCreateParams;
}

void ContextManager::print(tcu::TestLog &log, const VkDeviceCreateInfo &createInfo) const
{
    const std::string logFile = fs::path(m_commandLine.getLogFileName()).filename().string();
    if (logFile.find("devcaps") != std::string::npos)
    {
        auto msg = log << tcu::TestLog::Section("DevCaps", std::string()) << tcu::TestLog::Message;
        printDeviceCreateInfo(msg, createInfo);
        msg << tcu::TestLog::EndMessage << tcu::TestLog::EndSection;
    }
}

void ContextManager::setContextManager(de::SharedPtr<const ContextManager> cm, vkt::TestCase *testCase)
{
    testCase->setContextManager(cm);
}

template <class Stream>
Stream &printPhysicalDeviceFeatures(const VkPhysicalDeviceFeatures &features, Stream &str, uint32_t indent)
{
    const char endl = '\n';
    const std::string si(indent, ' ');
    if (features.robustBufferAccess)
        str << si << "robustBufferAccess: true" << endl;
    if (features.fullDrawIndexUint32)
        str << si << "fullDrawIndexUint32: true" << endl;
    if (features.imageCubeArray)
        str << si << "imageCubeArray: true" << endl;
    if (features.independentBlend)
        str << si << "independentBlend: true" << endl;
    if (features.geometryShader)
        str << si << "geometryShader: true" << endl;
    if (features.tessellationShader)
        str << si << "tessellationShader: true" << endl;
    if (features.sampleRateShading)
        str << si << "sampleRateShading: true" << endl;
    if (features.dualSrcBlend)
        str << si << "dualSrcBlend: true" << endl;
    if (features.logicOp)
        str << si << "logicOp: true" << endl;
    if (features.multiDrawIndirect)
        str << si << "multiDrawIndirect: true" << endl;
    if (features.drawIndirectFirstInstance)
        str << si << "drawIndirectFirstInstance: true" << endl;
    if (features.depthClamp)
        str << si << "depthClamp: true" << endl;
    if (features.depthBiasClamp)
        str << si << "depthBiasClamp: true" << endl;
    if (features.fillModeNonSolid)
        str << si << "fillModeNonSolid: true" << endl;
    if (features.depthBounds)
        str << si << "depthBounds: true" << endl;
    if (features.wideLines)
        str << si << "wideLines: true" << endl;
    if (features.largePoints)
        str << si << "largePoints: true" << endl;
    if (features.alphaToOne)
        str << si << "alphaToOne: true" << endl;
    if (features.multiViewport)
        str << si << "multiViewport: true" << endl;
    if (features.samplerAnisotropy)
        str << si << "samplerAnisotropy: true" << endl;
    if (features.textureCompressionETC2)
        str << si << "textureCompressionETC2: true" << endl;
    if (features.textureCompressionASTC_LDR)
        str << si << "textureCompressionASTC_LDR: true" << endl;
    if (features.textureCompressionBC)
        str << si << "textureCompressionBC: true" << endl;
    if (features.occlusionQueryPrecise)
        str << si << "occlusionQueryPrecise: true" << endl;
    if (features.pipelineStatisticsQuery)
        str << si << "pipelineStatisticsQuery: true" << endl;
    if (features.vertexPipelineStoresAndAtomics)
        str << si << "vertexPipelineStoresAndAtomics: true" << endl;
    if (features.fragmentStoresAndAtomics)
        str << si << "fragmentStoresAndAtomics: true" << endl;
    if (features.shaderTessellationAndGeometryPointSize)
        str << si << "shaderTessellationAndGeometryPointSize: true" << endl;
    if (features.shaderImageGatherExtended)
        str << si << "shaderImageGatherExtended: true" << endl;
    if (features.shaderStorageImageExtendedFormats)
        str << si << "shaderStorageImageExtendedFormats: true" << endl;
    if (features.shaderStorageImageMultisample)
        str << si << "shaderStorageImageMultisample: true" << endl;
    if (features.shaderStorageImageReadWithoutFormat)
        str << si << "shaderStorageImageReadWithoutFormat: true" << endl;
    if (features.shaderStorageImageWriteWithoutFormat)
        str << si << "shaderStorageImageWriteWithoutFormat: true" << endl;
    if (features.shaderUniformBufferArrayDynamicIndexing)
        str << si << "shaderUniformBufferArrayDynamicIndexing: true" << endl;
    if (features.shaderSampledImageArrayDynamicIndexing)
        str << si << "shaderSampledImageArrayDynamicIndexing: true" << endl;
    if (features.shaderStorageBufferArrayDynamicIndexing)
        str << si << "shaderStorageBufferArrayDynamicIndexing: true" << endl;
    if (features.shaderStorageImageArrayDynamicIndexing)
        str << si << "shaderStorageImageArrayDynamicIndexing: true" << endl;
    if (features.shaderClipDistance)
        str << si << "shaderClipDistance: true" << endl;
    if (features.shaderCullDistance)
        str << si << "shaderCullDistance: true" << endl;
    if (features.shaderFloat64)
        str << si << "shaderFloat64: true" << endl;
    if (features.shaderInt64)
        str << si << "shaderInt64: true" << endl;
    if (features.shaderInt16)
        str << si << "shaderInt16: true" << endl;
    if (features.shaderResourceResidency)
        str << si << "shaderResourceResidency: true" << endl;
    if (features.shaderResourceMinLod)
        str << si << "shaderResourceMinLod: true" << endl;
    if (features.sparseBinding)
        str << si << "sparseBinding: true" << endl;
    if (features.sparseResidencyBuffer)
        str << si << "sparseResidencyBuffer: true" << endl;
    if (features.sparseResidencyImage2D)
        str << si << "sparseResidencyImage2D: true" << endl;
    if (features.sparseResidencyImage3D)
        str << si << "sparseResidencyImage3D: true" << endl;
    if (features.sparseResidency2Samples)
        str << si << "sparseResidency2Samples: true" << endl;
    if (features.sparseResidency4Samples)
        str << si << "sparseResidency4Samples: true" << endl;
    if (features.sparseResidency8Samples)
        str << si << "sparseResidency8Samples: true" << endl;
    if (features.sparseResidency16Samples)
        str << si << "sparseResidency16Samples: true" << endl;
    if (features.sparseResidencyAliased)
        str << si << "sparseResidencyAliased: true" << endl;
    if (features.variableMultisampleRate)
        str << si << "variableMultisampleRate: true" << endl;
    if (features.inheritedQueries)
        str << si << "inheritedQueries: true" << endl;
    return str;
}

template <typename Stream>
Stream &printDeviceCreateInfo(Stream &str, const VkDeviceCreateInfo &createInfo)
{
    const char endl = '\n';
    str << "Trying to create logical device" << endl;
    str << "      enabledLayerCount:     " << createInfo.enabledLayerCount << endl;
    for (uint32_t i = 0; i < createInfo.enabledLayerCount; ++i)
    {
        str << "        " << i << ": " << createInfo.ppEnabledLayerNames[i] << endl;
    }
    str << "      enabledExtensionCount: " << createInfo.enabledExtensionCount << endl;
    for (uint32_t i = 0; i < createInfo.enabledExtensionCount; ++i)
    {
        str << "        " << i << ": " << createInfo.ppEnabledExtensionNames[i] << endl;
    }
    if (createInfo.pEnabledFeatures)
    {
        str << "      pEnabledFeatures: VkPhysicalDeviceFeatures" << endl;
        printPhysicalDeviceFeatures(*createInfo.pEnabledFeatures, str, 10);
    }
    else
    {
        str << "      pEnabledFeatures: nullptr" << endl;
    }
    if (createInfo.pNext)
    {
        int indent        = 0;
        const void *pNext = createInfo.pNext;
        str << "      pNext: ";
        while (pNext)
        {
            const VkBaseOutStructure *base = static_cast<const VkBaseOutStructure *>(pNext);
            if (indent)
                str << std::string(13, ' ');
            str << getStructureTypeName(base->sType) << endl;
            if (base->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
            {
                const VkPhysicalDeviceFeatures2 *f20 = static_cast<const VkPhysicalDeviceFeatures2 *>(pNext);
                const VkPhysicalDeviceFeatures &f10  = f20->features;
                str << "             features: {\n";
                printPhysicalDeviceFeatures(f10, str, 15);
                str << "             )\n";
            }

            pNext  = base->pNext;
            indent = 1;
        }
    }
    else
    {
        str << "      pNext: nullptr" << endl;
    }

    return str;
}

} // namespace vkt
