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
 * \brief VkSurface Tests
 *//*--------------------------------------------------------------------*/

#include "vktWsiSurfaceTests.hpp"

#include "vktTestCaseUtil.hpp"
#include "vktCustomInstancesDevices.hpp"
#include "vktNativeObjectsUtil.hpp"

#include "vkDefs.hpp"
#include "vkStrUtil.hpp"
#include "vkRef.hpp"
#include "vkQueryUtil.hpp"
#include "vkPrograms.hpp"
#include "vkWsiPlatform.hpp"
#include "vkWsiUtil.hpp"
#include "vkAllocationCallbackUtil.hpp"

#include "tcuTestLog.hpp"
#include "tcuFormatUtil.hpp"
#include "tcuPlatform.hpp"
#include "tcuResultCollector.hpp"
#include "tcuCommandLine.hpp"

#include "deUniquePtr.hpp"
#include "deStringUtil.hpp"
#include <cstring>

namespace vk
{

inline bool operator!=(const VkSurfaceFormatKHR &a, const VkSurfaceFormatKHR &b)
{
    return (a.format != b.format) || (a.colorSpace != b.colorSpace);
}

inline bool operator==(const VkSurfaceFormatKHR &a, const VkSurfaceFormatKHR &b)
{
    return !(a != b);
}

inline bool operator!=(const VkExtent2D &a, const VkExtent2D &b)
{
    return (a.width != b.width) || (a.height != b.height);
}

inline bool operator!=(const VkSurfaceCapabilitiesKHR &a, const VkSurfaceCapabilitiesKHR &b)
{
    return (a.minImageCount != b.minImageCount) || (a.maxImageCount != b.maxImageCount) ||
           (a.currentExtent != b.currentExtent) || (a.minImageExtent != b.minImageExtent) ||
           (a.maxImageExtent != b.maxImageExtent) || (a.maxImageArrayLayers != b.maxImageArrayLayers) ||
           (a.supportedTransforms != b.supportedTransforms) || (a.currentTransform != b.currentTransform) ||
           (a.supportedCompositeAlpha != b.supportedCompositeAlpha) || (a.supportedUsageFlags != b.supportedUsageFlags);
}

} // namespace vk

namespace vkt::wsi
{

namespace
{

using namespace vk;
using namespace vk::wsi;

using tcu::Maybe;
using tcu::TestLog;
using tcu::UVec2;

using de::MovePtr;
using de::UniquePtr;

using std::string;
using std::vector;

enum
{
    SURFACE_EXTENT_DETERMINED_BY_SWAPCHAIN_MAGIC = 0xffffffff
};

enum
{
    GUARD_SIZE  = 0x20, //!< Number of bytes to check
    GUARD_VALUE = 0xcd, //!< Data pattern
};

template <typename T>
class CheckIncompleteResult
{
public:
    virtual ~CheckIncompleteResult(void)
    {
    }
    virtual void getResult(const InstanceInterface &vki, const VkPhysicalDevice physDevice, const VkSurfaceKHR surface,
                           T *data) = 0;

    void operator()(tcu::ResultCollector &results, const InstanceInterface &vki, const VkPhysicalDevice physDevice,
                    const VkSurfaceKHR surface, const std::size_t expectedCompleteSize)
    {
        if (expectedCompleteSize == 0)
            return;

        vector<T> outputData(expectedCompleteSize);
        const uint32_t usedSize = static_cast<uint32_t>(expectedCompleteSize / 3);

        ValidateQueryBits::fillBits(outputData.begin(),
                                    outputData.end()); // unused entries should have this pattern intact
        m_count  = usedSize;
        m_result = VK_SUCCESS;

        getResult(vki, physDevice, surface, &outputData[0]); // update m_count and m_result

        if (m_count != usedSize || m_result != VK_INCOMPLETE ||
            !ValidateQueryBits::checkBits(outputData.begin() + m_count, outputData.end()))
            results.fail("Query didn't return VK_INCOMPLETE");
    }

protected:
    uint32_t m_count;
    VkResult m_result;
};

struct CheckPhysicalDeviceSurfaceFormatsIncompleteResult : public CheckIncompleteResult<VkSurfaceFormatKHR>
{
    void getResult(const InstanceInterface &vki, const VkPhysicalDevice physDevice, const VkSurfaceKHR surface,
                   VkSurfaceFormatKHR *data)
    {
        m_result = vki.getPhysicalDeviceSurfaceFormatsKHR(physDevice, surface, &m_count, data);
    }
};

struct CheckPhysicalDeviceSurfacePresentModesIncompleteResult : public CheckIncompleteResult<VkPresentModeKHR>
{
    void getResult(const InstanceInterface &vki, const VkPhysicalDevice physDevice, const VkSurfaceKHR surface,
                   VkPresentModeKHR *data)
    {
        m_result = vki.getPhysicalDeviceSurfacePresentModesKHR(physDevice, surface, &m_count, data);
    }
};

typedef vector<VkExtensionProperties> Extensions;

static auto getRequiredWsiInstanceExtensions(vk::wsi::Type wsiType)
{
    vector<string> extensions{"VK_KHR_surface", getExtensionName(wsiType)};

    if (isDisplaySurface(wsiType))
        extensions.push_back("VK_KHR_display");

    // VUID-vkCreateInstance-ppEnabledExtensionNames-01388
    if (wsiType == TYPE_DIRECT_DRM)
        extensions.push_back("VK_EXT_direct_mode_display");

    return extensions;
}

CustomInstance createInstanceWithWsi(Context &context, Type wsiType, const vector<string> extraExtensions,
                                     const VkAllocationCallbacks *pAllocator = nullptr)
{
    const uint32_t version    = context.getUsedApiVersion();
    vector<string> extensions = getRequiredWsiInstanceExtensions(wsiType);

    extensions.insert(extensions.end(), extraExtensions.begin(), extraExtensions.end());

    vector<string> instanceExtensions;
    for (const auto &ext : extensions)
    {
        if (!isCoreInstanceExtension(version, ext))
            instanceExtensions.push_back(ext);
    }

    return vkt::createCustomInstanceWithExtensions(context, instanceExtensions, pAllocator);
}

struct InstanceHelper
{
    const vector<VkExtensionProperties> supportedExtensions;
    const InstanceWrapper instance;
    const InstanceInterface &vki;

    InstanceHelper(Context &context, Type wsiType, const VkAllocationCallbacks *pAllocator = nullptr)
        : supportedExtensions(enumerateInstanceExtensionProperties(context.getPlatformInterface(), nullptr))
        , instance(createInstanceWithWsi(context, wsiType, vector<string>(), pAllocator))
        , vki(instance.getDriver())
    {
    }

    InstanceHelper(Context &context, Type wsiType, const vector<string> &extensions,
                   const VkAllocationCallbacks *pAllocator = nullptr)
        : supportedExtensions(enumerateInstanceExtensionProperties(context.getPlatformInterface(), nullptr))
        , instance(createInstanceWithWsi(context, wsiType, extensions, pAllocator))
        , vki(instance.getDriver())
    {
    }
};

void commonCheckSupport(Context &context, Type wsiType)
{
    for (const auto &ext : getRequiredWsiInstanceExtensions(wsiType))
        context.requireInstanceFunctionality(ext);
}

tcu::TestStatus createSurfaceTest(Context &context, Type wsiType)
{
    const InstanceHelper instHelper(context, wsiType);
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));

    return tcu::TestStatus::pass("Creating surface succeeded");
}

void checkQuerySurfaceCounterSupport(Context &context, Type wsiType)
{
    commonCheckSupport(context, wsiType);
    context.requireInstanceFunctionality("VK_KHR_display");
    context.requireInstanceFunctionality("VK_EXT_display_surface_counter");
}

tcu::TestStatus querySurfaceCounterTest(Context &context, Type wsiType)
{
    const InstanceHelper instHelper(context, wsiType, {"VK_KHR_display", "VK_EXT_display_surface_counter"});
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const vk::InstanceInterface &vki          = instHelper.vki;
    const vk::VkPhysicalDevice physicalDevice = instHelper.instance.getPhysicalDevice();
    const bool isDisplay                      = isDisplaySurface(wsiType);

    VkBool32 surfaceSupported;
    vki.getPhysicalDeviceSurfaceSupportKHR(physicalDevice, 0u, surface.get(), &surfaceSupported);
    if (!surfaceSupported)
        TCU_THROW(NotSupportedError, "Surface is not supported by physical device");

    const vk::VkSurfaceCapabilities2EXT capsExt =
        getPhysicalDeviceSurfaceCapabilities2EXT(vki, physicalDevice, surface.get());
    const vk::VkSurfaceCapabilitiesKHR capsKhr =
        getPhysicalDeviceSurfaceCapabilities(vki, physicalDevice, surface.get());

    if (!sameSurfaceCapabilities(capsKhr, capsExt))
    {
        return tcu::TestStatus::fail("KHR and EXT surface capabilities do not match");
    }

    if (!isDisplay && capsExt.supportedSurfaceCounters != 0)
    {
        return tcu::TestStatus::fail("supportedSurfaceCounters nonzero (" +
                                     de::toString(capsExt.supportedSurfaceCounters) + ") for non-display surface");
    }

    return tcu::TestStatus::pass("Pass");
}

tcu::TestStatus createSurfaceCustomAllocatorTest(Context &context, Type wsiType)
{
    AllocationCallbackRecorder allocationRecorder(getSystemAllocator());
    tcu::TestLog &log = context.getTestContext().getLog();

    {
        const InstanceHelper instHelper(context, wsiType, allocationRecorder.getCallbacks());
        const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
        const Unique<VkSurfaceKHR> surface(
            createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(), native.getWindow(),
                          context.getTestContext().getCommandLine(), allocationRecorder.getCallbacks()));

        if (!validateAndLog(log, allocationRecorder,
                            (1u << VK_SYSTEM_ALLOCATION_SCOPE_OBJECT) | (1u << VK_SYSTEM_ALLOCATION_SCOPE_INSTANCE)))
            return tcu::TestStatus::fail("Detected invalid system allocation callback");
    }

    if (!validateAndLog(log, allocationRecorder, 0u))
        return tcu::TestStatus::fail("Detected invalid system allocation callback");

    if (allocationRecorder.getRecordsBegin() == allocationRecorder.getRecordsEnd())
        return tcu::TestStatus(QP_TEST_RESULT_QUALITY_WARNING, "Allocation callbacks were not used");
    else
        return tcu::TestStatus::pass("Creating surface succeeded using custom allocator");
}

tcu::TestStatus createSurfaceSimulateOOMTest(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();

    for (uint32_t numPassingAllocs = 0; numPassingAllocs <= 1024u; ++numPassingAllocs)
    {
        AllocationCallbackRecorder allocationRecorder(getSystemAllocator());
        DeterministicFailAllocator failingAllocator(allocationRecorder.getCallbacks(),
                                                    DeterministicFailAllocator::MODE_DO_NOT_COUNT, 0);
        bool gotOOM = false;

        log << TestLog::Message << "Testing with " << numPassingAllocs << " first allocations succeeding"
            << TestLog::EndMessage;

        try
        {
            const InstanceHelper instHelper(context, wsiType, failingAllocator.getCallbacks());

            // OOM is not simulated for VkInstance as we don't want to spend time
            // testing OOM paths inside instance creation.
            failingAllocator.reset(DeterministicFailAllocator::MODE_COUNT_AND_FAIL, numPassingAllocs);

            const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
            const Unique<VkSurfaceKHR> surface(
                createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(), native.getWindow(),
                              context.getTestContext().getCommandLine(), failingAllocator.getCallbacks()));

            if (!validateAndLog(log, allocationRecorder,
                                (1u << VK_SYSTEM_ALLOCATION_SCOPE_OBJECT) |
                                    (1u << VK_SYSTEM_ALLOCATION_SCOPE_INSTANCE)))
                return tcu::TestStatus::fail("Detected invalid system allocation callback");
        }
        catch (const OutOfMemoryError &e)
        {
            log << TestLog::Message << "Got " << e.getError() << TestLog::EndMessage;
            gotOOM = true;
        }

        if (!validateAndLog(log, allocationRecorder, 0u))
            return tcu::TestStatus::fail("Detected invalid system allocation callback");

        if (!gotOOM)
        {
            log << TestLog::Message << "Creating surface succeeded!" << TestLog::EndMessage;

            if (numPassingAllocs == 0)
                return tcu::TestStatus(QP_TEST_RESULT_QUALITY_WARNING, "Allocation callbacks were not used");
            else
                return tcu::TestStatus::pass("OOM simulation completed");
        }
    }

    return tcu::TestStatus(QP_TEST_RESULT_QUALITY_WARNING, "Creating surface did not succeed, callback limit exceeded");
}

uint32_t getNumQueueFamilies(const InstanceInterface &vki, VkPhysicalDevice physicalDevice)
{
    uint32_t numFamilies = 0;

    vki.getPhysicalDeviceQueueFamilyProperties(physicalDevice, &numFamilies, nullptr);

    return numFamilies;
}

tcu::TestStatus querySurfaceSupportTest(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const InstanceHelper instHelper(context, wsiType);
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);

    // On Android surface must be supported by all devices and queue families
    const bool expectSupportedOnAll = wsiType == TYPE_ANDROID;

    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        const VkPhysicalDevice physicalDevice = physicalDevices[deviceNdx];
        const uint32_t numQueueFamilies       = getNumQueueFamilies(instHelper.vki, physicalDevice);

        for (uint32_t queueFamilyNdx = 0; queueFamilyNdx < numQueueFamilies; ++queueFamilyNdx)
        {
            const VkBool32 isSupported =
                getPhysicalDeviceSurfaceSupport(instHelper.vki, physicalDevice, queueFamilyNdx, *surface);

            log << TestLog::Message << "Device " << deviceNdx << ", queue family " << queueFamilyNdx << ": "
                << (isSupported == VK_FALSE ? "NOT " : "") << "supported" << TestLog::EndMessage;

            if (expectSupportedOnAll && !isSupported)
                results.fail("Surface must be supported by all devices and queue families");
        }
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

void checkPresentationTestSupport(Context &context, Type wsiType)
{
    commonCheckSupport(context, wsiType);

    // There is no implementation of getPhysicalDevicePresentationSupport for DRM.
    if (wsiType == TYPE_DIRECT_DRM)
        TCU_THROW(NotSupportedError, "No presentation support query for Drm.");

    if (wsiType == TYPE_DIRECT)
        TCU_THROW(NotSupportedError, "No presentation support query for direct display.");
}

tcu::TestStatus queryPresentationSupportTest(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const InstanceHelper instHelper(context, wsiType);
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);

    native.getDisplay();
    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        const VkPhysicalDevice physicalDevice = physicalDevices[deviceNdx];
        const uint32_t numQueueFamilies       = getNumQueueFamilies(instHelper.vki, physicalDevice);

        for (uint32_t queueFamilyNdx = 0; queueFamilyNdx < numQueueFamilies; ++queueFamilyNdx)
        {
            VkBool32 isPresentationSupported = getPhysicalDevicePresentationSupport(
                instHelper.vki, physicalDevice, queueFamilyNdx, wsiType, native.getDisplay());
            VkBool32 isSurfaceSupported =
                getPhysicalDeviceSurfaceSupport(instHelper.vki, physicalDevice, queueFamilyNdx, *surface);

            log << TestLog::Message << "Device " << deviceNdx << ", queue family " << queueFamilyNdx
                << ": presentation " << (isPresentationSupported == VK_FALSE ? "NOT " : "") << "supported. Surface "
                << (isSurfaceSupported == VK_FALSE ? "NOT " : "") << "supported." << TestLog::EndMessage;

            if (isPresentationSupported != isSurfaceSupported)
                results.fail("Presentation support is different from surface support");
        }
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

bool isSupportedByAnyQueue(const InstanceInterface &vki, VkPhysicalDevice physicalDevice, VkSurfaceKHR surface)
{
    const uint32_t numQueueFamilies = getNumQueueFamilies(vki, physicalDevice);

    for (uint32_t queueFamilyNdx = 0; queueFamilyNdx < numQueueFamilies; ++queueFamilyNdx)
    {
        if (getPhysicalDeviceSurfaceSupport(vki, physicalDevice, queueFamilyNdx, surface) != VK_FALSE)
            return true;
    }

    return false;
}

void validateSurfaceCapabilities(tcu::ResultCollector &results, const VkSurfaceCapabilitiesKHR &capabilities)
{
    results.check(capabilities.minImageCount > 0, "minImageCount must be larger than 0");

    results.check(capabilities.minImageExtent.width > 0 && capabilities.minImageExtent.height > 0,
                  "minImageExtent dimensions must be larger than 0");

    results.check(capabilities.maxImageExtent.width > 0 && capabilities.maxImageExtent.height > 0,
                  "maxImageExtent dimensions must be larger than 0");

    results.check(capabilities.minImageExtent.width <= capabilities.maxImageExtent.width &&
                      capabilities.minImageExtent.height <= capabilities.maxImageExtent.height,
                  "maxImageExtent must be larger or equal to minImageExtent");

    if (capabilities.currentExtent.width != SURFACE_EXTENT_DETERMINED_BY_SWAPCHAIN_MAGIC ||
        capabilities.currentExtent.height != SURFACE_EXTENT_DETERMINED_BY_SWAPCHAIN_MAGIC)
    {
        results.check(capabilities.currentExtent.width > 0 && capabilities.currentExtent.height > 0,
                      "currentExtent dimensions must be larger than 0");

        results.check(de::inRange(capabilities.currentExtent.width, capabilities.minImageExtent.width,
                                  capabilities.maxImageExtent.width) &&
                          de::inRange(capabilities.currentExtent.height, capabilities.minImageExtent.height,
                                      capabilities.maxImageExtent.height),
                      "currentExtent is not in supported extent limits");
    }

    results.check(capabilities.maxImageArrayLayers > 0, "maxImageArrayLayers must be larger than 0");

    results.check((capabilities.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0,
                  "VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT must be set in supportedUsageFlags");

    results.check(capabilities.supportedTransforms != 0, "At least one transform must be supported");

    results.check(dePop32(capabilities.currentTransform) != 0, "Invalid currentTransform");

    results.check((capabilities.supportedTransforms & capabilities.currentTransform) != 0,
                  "currentTransform is not supported by surface");

    results.check(capabilities.supportedCompositeAlpha != 0, "At least one alpha mode must be supported");
}

tcu::TestStatus querySurfaceCapabilitiesTest(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const InstanceHelper instHelper(context, wsiType);
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);

    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        if (isSupportedByAnyQueue(instHelper.vki, physicalDevices[deviceNdx], *surface))
        {
            const VkSurfaceCapabilitiesKHR capabilities =
                getPhysicalDeviceSurfaceCapabilities(instHelper.vki, physicalDevices[deviceNdx], *surface);

            log << TestLog::Message << "Device " << deviceNdx << ": " << capabilities << TestLog::EndMessage;

            validateSurfaceCapabilities(results, capabilities);
        }
        // else skip query as surface is not supported by the device
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

void checkQuerySurfaceCapabilities2Support(Context &context, Type wsiType)
{
    commonCheckSupport(context, wsiType);
    context.requireInstanceFunctionality("VK_KHR_get_surface_capabilities2");
}

// Compares the members: memcmp would also compare the padding bytes after sType.
bool equalSurfaceInfo(const VkPhysicalDeviceSurfaceInfo2KHR &a, const VkPhysicalDeviceSurfaceInfo2KHR &b)
{
    return a.sType == b.sType && a.pNext == b.pNext && a.surface == b.surface;
}

tcu::TestStatus querySurfaceCapabilities2Test(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const InstanceHelper instHelper(context, wsiType, vector<string>(1, string("VK_KHR_get_surface_capabilities2")));
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);

    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        if (isSupportedByAnyQueue(instHelper.vki, physicalDevices[deviceNdx], *surface))
        {
            const VkSurfaceCapabilitiesKHR refCapabilities =
                getPhysicalDeviceSurfaceCapabilities(instHelper.vki, physicalDevices[deviceNdx], *surface);
            VkSurfaceCapabilities2KHR extCapabilities;

            std::memset(&extCapabilities, 0xcd, sizeof(VkSurfaceCapabilities2KHR));
            extCapabilities.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR;
            extCapabilities.pNext = nullptr;

            {
                const VkPhysicalDeviceSurfaceInfo2KHR surfaceInfo = {
                    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR, nullptr, *surface};
                VkPhysicalDeviceSurfaceInfo2KHR infoCopy;

                std::memcpy(&infoCopy, &surfaceInfo, sizeof(VkPhysicalDeviceSurfaceInfo2KHR));

                VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceCapabilities2KHR(physicalDevices[deviceNdx],
                                                                                 &surfaceInfo, &extCapabilities));

                results.check(equalSurfaceInfo(surfaceInfo, infoCopy), "Driver wrote into input struct");
            }

            results.check(extCapabilities.sType == VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR &&
                              extCapabilities.pNext == nullptr,
                          "sType/pNext modified");

            if (refCapabilities != extCapabilities.surfaceCapabilities)
            {
                log << TestLog::Message << "Device " << deviceNdx << ": expected " << refCapabilities << ", got "
                    << extCapabilities.surfaceCapabilities << TestLog::EndMessage;
                results.fail("Mismatch between VK_KHR_surface and VK_KHR_surface2 query results");
            }
        }
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

tcu::TestStatus querySurfaceCapabilities2ExtendedFlagsTest(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const InstanceHelper instHelper(context, wsiType, vector<string>(1, string("VK_KHR_get_surface_capabilities2")));
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);

    bool anyDeviceSupportsExtendedFlags = false;
    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        const std::vector<VkExtensionProperties> deviceExtensions(
            enumerateDeviceExtensionProperties(instHelper.vki, physicalDevices[deviceNdx], nullptr));
        if (!isExtensionStructSupported(deviceExtensions, RequiredExtension("VK_KHR_extended_flags")))
            continue;

        anyDeviceSupportsExtendedFlags = true;
        if (isSupportedByAnyQueue(instHelper.vki, physicalDevices[deviceNdx], *surface))
        {
            VkSurfaceCapabilitiesKHR refCapabilities =
                getPhysicalDeviceSurfaceCapabilities(instHelper.vki, physicalDevices[deviceNdx], *surface);

            VkImageUsageFlags2CreateInfoKHR usageFlags2Info = {
                VK_STRUCTURE_TYPE_IMAGE_USAGE_FLAGS_2_CREATE_INFO_KHR,
                nullptr,
                (VkImageUsageFlags2KHR)0u,
            };
            VkSurfaceCapabilities2KHR extCapabilities;
            std::memset(&extCapabilities, 0xcd, sizeof(VkSurfaceCapabilities2KHR));
            extCapabilities.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR;
            extCapabilities.pNext = &usageFlags2Info;

            {
                const VkPhysicalDeviceSurfaceInfo2KHR surfaceInfo = {
                    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR, nullptr, *surface};
                VkPhysicalDeviceSurfaceInfo2KHR infoCopy;

                std::memcpy(&infoCopy, &surfaceInfo, sizeof(VkPhysicalDeviceSurfaceInfo2KHR));

                VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceCapabilities2KHR(physicalDevices[deviceNdx],
                                                                                 &surfaceInfo, &extCapabilities));

                results.check(equalSurfaceInfo(surfaceInfo, infoCopy), "Driver wrote into input struct");
            }

            results.check(extCapabilities.sType == VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR, "sType modified");

            if (refCapabilities.supportedUsageFlags != ((uint32_t)usageFlags2Info.usage))
            {
                log << TestLog::Message << "Device " << deviceNdx << ": expected usage "
                    << refCapabilities.supportedUsageFlags << ", got " << usageFlags2Info.usage << TestLog::EndMessage;
                results.fail("Mismatch between VK_KHR_surface and VK_KHR_surface2 with VkImageUsageFlags2CreateInfoKHR "
                             "query results");
            }
            else
            {
                // Ignore supportedUsageFlags
                refCapabilities.supportedUsageFlags                     = 0u;
                extCapabilities.surfaceCapabilities.supportedUsageFlags = 0u;

                if (refCapabilities != extCapabilities.surfaceCapabilities)
                {
                    log << TestLog::Message << "Device " << deviceNdx << ": expected " << refCapabilities << ", got "
                        << extCapabilities.surfaceCapabilities << TestLog::EndMessage;
                    results.fail("Mismatch between VK_KHR_surface and VK_KHR_surface2 query results");
                }
            }
        }
    }
    if (!anyDeviceSupportsExtendedFlags)
        TCU_THROW(NotSupportedError, "Extension VK_KHR_extended_flags not supported");

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

void checkQuerySurfaceProtectedCapabilitiesSupport(Context &context, Type wsiType)
{
    commonCheckSupport(context, wsiType);
    context.requireInstanceFunctionality("VK_KHR_get_surface_capabilities2");
    context.requireInstanceFunctionality("VK_KHR_surface_protected_capabilities");
}

tcu::TestStatus querySurfaceProtectedCapabilitiesTest(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    vector<string> requiredExtensions{"VK_KHR_get_surface_capabilities2", "VK_KHR_surface_protected_capabilities"};
    const InstanceHelper instHelper(context, wsiType, requiredExtensions);
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);

    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        if (isSupportedByAnyQueue(instHelper.vki, physicalDevices[deviceNdx], *surface))
        {
            VkSurfaceCapabilities2KHR extCapabilities;
            VkSurfaceProtectedCapabilitiesKHR extProtectedCapabilities;

            std::memset(&extProtectedCapabilities, 0xcd, sizeof(VkSurfaceProtectedCapabilitiesKHR));
            extProtectedCapabilities.sType = VK_STRUCTURE_TYPE_SURFACE_PROTECTED_CAPABILITIES_KHR;
            extProtectedCapabilities.pNext = nullptr;

            std::memset(&extCapabilities, 0xcd, sizeof(VkSurfaceCapabilities2KHR));
            extCapabilities.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR;
            extCapabilities.pNext = &extProtectedCapabilities;

            {
                VkPhysicalDeviceSurfaceInfo2KHR infoCopy;
                const VkPhysicalDeviceSurfaceInfo2KHR surfaceInfo = {
                    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR, nullptr, *surface};

                std::memcpy(&infoCopy, &surfaceInfo, sizeof(VkPhysicalDeviceSurfaceInfo2KHR));

                VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceCapabilities2KHR(physicalDevices[deviceNdx],
                                                                                 &surfaceInfo, &extCapabilities));

                results.check(equalSurfaceInfo(surfaceInfo, infoCopy), "Driver wrote into input struct");
            }

            results.check(extCapabilities.sType == VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR &&
                              extCapabilities.pNext == &extProtectedCapabilities,
                          "sType/pNext modified");

            results.check(extProtectedCapabilities.sType == VK_STRUCTURE_TYPE_SURFACE_PROTECTED_CAPABILITIES_KHR &&
                              extProtectedCapabilities.pNext == nullptr,
                          "sType/pNext modified");

            results.check(extProtectedCapabilities.supportsProtected == 0 ||
                              extProtectedCapabilities.supportsProtected == 1,
                          "supportsProtected ");
        }
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

void validateSurfaceFormats(tcu::ResultCollector &results, Type wsiType, const vector<VkSurfaceFormatKHR> &formats)
{
    const VkSurfaceFormatKHR *requiredFormats = nullptr;
    size_t numRequiredFormats                 = 0;

    if (wsiType == TYPE_ANDROID)
    {
        static const VkSurfaceFormatKHR s_androidFormats[] = {
            {VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
            {VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
            {VK_FORMAT_R5G6B5_UNORM_PACK16, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}};

        requiredFormats    = &s_androidFormats[0];
        numRequiredFormats = DE_LENGTH_OF_ARRAY(s_androidFormats);
    }

    for (size_t ndx = 0; ndx < numRequiredFormats; ++ndx)
    {
        const VkSurfaceFormatKHR &requiredFormat = requiredFormats[ndx];

        if (!de::contains(formats.begin(), formats.end(), requiredFormat))
            results.fail(de::toString(requiredFormat) + " not supported");
    }

    // Check that there are no duplicates
    for (size_t ndx = 1; ndx < formats.size(); ++ndx)
    {
        if (de::contains(formats.begin(), formats.begin() + ndx, formats[ndx]))
            results.fail("Found duplicate entry " + de::toString(formats[ndx]));
    }
}

tcu::TestStatus querySurfaceFormatsTest(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const InstanceHelper instHelper(context, wsiType);
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);

    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        if (isSupportedByAnyQueue(instHelper.vki, physicalDevices[deviceNdx], *surface))
        {
            uint32_t numFormats = 0;

            VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceFormatsKHR(physicalDevices[deviceNdx], *surface,
                                                                       &numFormats, nullptr));

            std::vector<VkSurfaceFormatKHR> formats(numFormats + 1);

            if (numFormats > 0)
            {
                const uint32_t numFormatsOrig = numFormats;

                // check if below call properly overwrites formats count
                numFormats++;

                VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceFormatsKHR(physicalDevices[deviceNdx], *surface,
                                                                           &numFormats, &formats[0]));

                if (numFormats != numFormatsOrig)
                    results.fail("Format count changed between calls");
            }

            formats.pop_back();

            log << TestLog::Message << "Device " << deviceNdx << ": "
                << tcu::formatArray(formats.begin(), formats.end()) << TestLog::EndMessage;

            validateSurfaceFormats(results, wsiType, formats);
            CheckPhysicalDeviceSurfaceFormatsIncompleteResult()(results, instHelper.vki, physicalDevices[deviceNdx],
                                                                *surface, formats.size());
        }
        // else skip query as surface is not supported by the device
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

void checkGoogleSurfacelessQuerySupport(Context &context, Type wsiType)
{
    commonCheckSupport(context, wsiType);
    context.requireInstanceFunctionality("VK_GOOGLE_surfaceless_query");
}

tcu::TestStatus querySurfaceFormatsTestSurfaceless(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const InstanceHelper instHelper(context, wsiType, vector<string>(1, string("VK_GOOGLE_surfaceless_query")));
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const VkSurfaceKHR nullSurface                 = VK_NULL_HANDLE;
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);

    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        if (isSupportedByAnyQueue(instHelper.vki, physicalDevices[deviceNdx], *surface))
        {
            uint32_t numFormatsSurface = 0;
            uint32_t numFormatsNull    = 0;

            VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceFormatsKHR(physicalDevices[deviceNdx], *surface,
                                                                       &numFormatsSurface, nullptr));
            VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceFormatsKHR(physicalDevices[deviceNdx], nullSurface,
                                                                       &numFormatsNull, nullptr));

            if (numFormatsSurface != numFormatsNull)
            {
                results.fail("Number of formats do not match");
                continue;
            }

            std::vector<VkSurfaceFormatKHR> formatsSurface(numFormatsSurface + 1);
            std::vector<VkSurfaceFormatKHR> formatsNull(numFormatsSurface + 1);

            if (numFormatsSurface > 0)
            {
                VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceFormatsKHR(physicalDevices[deviceNdx], *surface,
                                                                           &numFormatsSurface, &formatsSurface[0]));
                VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceFormatsKHR(physicalDevices[deviceNdx], nullSurface,
                                                                           &numFormatsSurface, &formatsNull[0]));
            }

            formatsSurface.pop_back();
            formatsNull.pop_back();

            for (uint32_t i = 0; i < numFormatsSurface; i++)
            {
                if (formatsSurface[i].colorSpace != formatsNull[i].colorSpace ||
                    formatsSurface[i].format != formatsNull[i].format)
                {
                    results.fail("Surface formats do not match");
                }
            }
        }
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

tcu::TestStatus querySurfaceFormats2Test(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const InstanceHelper instHelper(context, wsiType, vector<string>(1, string("VK_KHR_get_surface_capabilities2")));
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);

    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        if (isSupportedByAnyQueue(instHelper.vki, physicalDevices[deviceNdx], *surface))
        {
            const vector<VkSurfaceFormatKHR> refFormats =
                getPhysicalDeviceSurfaceFormats(instHelper.vki, physicalDevices[deviceNdx], *surface);
            const VkPhysicalDeviceSurfaceInfo2KHR surfaceInfo = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR,
                                                                 nullptr, *surface};
            uint32_t numFormats                               = 0;

            VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceFormats2KHR(physicalDevices[deviceNdx], &surfaceInfo,
                                                                        &numFormats, nullptr));

            if ((size_t)numFormats != refFormats.size())
                results.fail("vkGetPhysicalDeviceSurfaceFormats2KHR() returned different number of formats");

            if (numFormats > 0)
            {
                vector<VkSurfaceFormat2KHR> formats(numFormats + 1);

                for (size_t ndx = 0; ndx < formats.size(); ++ndx)
                {
                    formats[ndx].sType = VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR;
                    formats[ndx].pNext = nullptr;
                }

                const uint32_t numFormatsOrig = numFormats;

                // check if below call properly overwrites formats count
                numFormats++;

                VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceFormats2KHR(physicalDevices[deviceNdx], &surfaceInfo,
                                                                            &numFormats, &formats[0]));

                if ((size_t)numFormats != numFormatsOrig)
                    results.fail("Format count changed between calls");

                formats.pop_back();

                {
                    vector<VkSurfaceFormatKHR> extFormats(formats.size());

                    for (size_t ndx = 0; ndx < formats.size(); ++ndx)
                    {
                        results.check(formats[ndx].sType == VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR &&
                                          formats[ndx].pNext == nullptr,
                                      "sType/pNext modified");
                        extFormats[ndx] = formats[ndx].surfaceFormat;
                    }

                    for (size_t ndx = 0; ndx < refFormats.size(); ++ndx)
                    {
                        if (!de::contains(extFormats.begin(), extFormats.end(), refFormats[ndx]))
                            results.fail(de::toString(refFormats[ndx]) + " missing from extended query");
                    }
                }

                // Check VK_INCOMPLETE
                {
                    vector<VkSurfaceFormat2KHR> formatsClone(formats);
                    uint32_t numToSupply = numFormats / 2;
                    VkResult queryResult;

                    ValidateQueryBits::fillBits(formatsClone.begin() + numToSupply, formatsClone.end());

                    queryResult = instHelper.vki.getPhysicalDeviceSurfaceFormats2KHR(
                        physicalDevices[deviceNdx], &surfaceInfo, &numToSupply, &formatsClone[0]);

                    results.check(queryResult == VK_INCOMPLETE, "Expected VK_INCOMPLETE");
                    results.check(ValidateQueryBits::checkBits(formatsClone.begin() + numToSupply, formatsClone.end()),
                                  "Driver wrote past last element");

                    for (size_t ndx = 0; ndx < (size_t)numToSupply; ++ndx)
                    {
                        results.check(formatsClone[ndx].sType == VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR &&
                                          formatsClone[ndx].pNext == nullptr &&
                                          formatsClone[ndx].surfaceFormat == formats[ndx].surfaceFormat,
                                      "Returned element " + de::toString(ndx) + " is different");
                    }
                }
            }
        }
        // else skip query as surface is not supported by the device
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

void validateSurfacePresentModes(tcu::ResultCollector &results, Type wsiType, const vector<VkPresentModeKHR> &modes)
{
    results.check(de::contains(modes.begin(), modes.end(), VK_PRESENT_MODE_FIFO_KHR),
                  "VK_PRESENT_MODE_FIFO_KHR is not supported");

    if (wsiType == TYPE_ANDROID)
        results.check(de::contains(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR),
                      "VK_PRESENT_MODE_MAILBOX_KHR is not supported");
}

void checkFullScreenExclusiveSupport(Context &context, Type wsiType)
{
    commonCheckSupport(context, wsiType);
    context.requireDeviceFunctionality("VK_EXT_full_screen_exclusive");
}

tcu::TestStatus querySurfacePresentModes2Test(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const InstanceHelper instHelper(context, wsiType);
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);
    const std::vector<VkExtensionProperties> deviceExtensions(
        enumerateDeviceExtensionProperties(instHelper.vki, instHelper.instance.getPhysicalDevice(), nullptr));

    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        const std::vector<VkExtensionProperties> deviceNdxExtensions(
            enumerateDeviceExtensionProperties(instHelper.vki, physicalDevices[deviceNdx], nullptr));
        if (!isExtensionStructSupported(deviceNdxExtensions, RequiredExtension("VK_EXT_full_screen_exclusive")))
            continue;

        if (isSupportedByAnyQueue(instHelper.vki, physicalDevices[deviceNdx], *surface))
        {
            const VkPhysicalDeviceSurfaceInfo2KHR surfaceInfo = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR,
                                                                 nullptr, *surface};

            uint32_t numModesRef = 0;
            uint32_t numModes    = 0;

            VK_CHECK(instHelper.vki.getPhysicalDeviceSurfacePresentModesKHR(physicalDevices[deviceNdx], *surface,
                                                                            &numModesRef, nullptr));
            VK_CHECK(instHelper.vki.getPhysicalDeviceSurfacePresentModes2EXT(physicalDevices[deviceNdx], &surfaceInfo,
                                                                             &numModes, nullptr));

            if (numModes != numModesRef)
            {
                results.fail("Number of modes do not match");
                continue;
            }

            vector<VkPresentModeKHR> modes(numModes + 1);

            if (numModes > 0)
            {
                const uint32_t numModesOrig = numModes;

                // check if below call properly overwrites mode count
                numModes++;

                VK_CHECK(instHelper.vki.getPhysicalDeviceSurfacePresentModes2EXT(physicalDevices[deviceNdx],
                                                                                 &surfaceInfo, &numModes, &modes[0]));

                if ((size_t)numModes != numModesOrig)
                    TCU_FAIL("Mode count changed between calls");
            }

            modes.pop_back();

            log << TestLog::Message << "Device " << deviceNdx << ": " << tcu::formatArray(modes.begin(), modes.end())
                << TestLog::EndMessage;

            validateSurfacePresentModes(results, wsiType, modes);
            if (numModes > 1)
            {
                numModes /= 2;
                vk::VkResult res = instHelper.vki.getPhysicalDeviceSurfacePresentModes2EXT(
                    physicalDevices[deviceNdx], &surfaceInfo, &numModes, &modes[0]);
                if (res != VK_INCOMPLETE)
                    TCU_FAIL("Failed to fetch incomplete results");
            }
        }
        // else skip query as surface is not supported by the device
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

void checkQuerySurfacePresentModes2Support(Context &context, Type wsiType)
{
    commonCheckSupport(context, wsiType);
    context.requireInstanceFunctionality("VK_GOOGLE_surfaceless_query");
    context.requireDeviceFunctionality("VK_EXT_full_screen_exclusive");
}

tcu::TestStatus querySurfacePresentModes2TestSurfaceless(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const std::string extensionName = "VK_GOOGLE_surfaceless_query";
    const InstanceHelper instHelper(context, wsiType, vector<string>(1, extensionName), nullptr);
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const VkSurfaceKHR nullSurface                 = VK_NULL_HANDLE;
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);
    const std::vector<vk::VkExtensionProperties> deviceExtensions(
        enumerateDeviceExtensionProperties(instHelper.vki, instHelper.instance.getPhysicalDevice(), nullptr));
    const vector<VkPresentModeKHR> validPresentModes{VK_PRESENT_MODE_FIFO_KHR,
                                                     VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR,
                                                     VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR};

    if (!isExtensionStructSupported(deviceExtensions, RequiredExtension("VK_EXT_full_screen_exclusive")))
        return tcu::TestStatus(QP_TEST_RESULT_NOT_SUPPORTED, "Extension VK_EXT_full_screen_exclusive not supported");

    // Ensure "VK_GOOGLE_surfaceless_query" extension's spec version is at least 2
    {
        uint32_t propertyCount = 0u;
        std::vector<vk::VkExtensionProperties> extensionsProperties;
        vk::VkResult extensionResult;

        extensionResult =
            context.getPlatformInterface().enumerateInstanceExtensionProperties(nullptr, &propertyCount, nullptr);
        if (extensionResult != vk::VK_SUCCESS)
            return tcu::TestStatus(QP_TEST_RESULT_FAIL,
                                   "Failed to retrieve spec version for extension " + extensionName);

        extensionsProperties.resize(propertyCount);

        extensionResult = context.getPlatformInterface().enumerateInstanceExtensionProperties(
            nullptr, &propertyCount, extensionsProperties.data());
        if (extensionResult != vk::VK_SUCCESS)
            return tcu::TestStatus(QP_TEST_RESULT_FAIL,
                                   "Failed to retrieve spec version for extension " + extensionName);

        for (const auto &property : extensionsProperties)
        {
            if (property.extensionName == extensionName)
            {
                if (property.specVersion < 2)
                    return tcu::TestStatus(QP_TEST_RESULT_NOT_SUPPORTED,
                                           "VK_GOOGLE_surfaceless_query is version 1. Need version 2 or higher");
                break;
            }
        }
    }

    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        const VkPhysicalDeviceSurfaceInfo2KHR nullSurfaceInfo = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR,
                                                                 nullptr, nullSurface};
        uint32_t numModesNull                                 = 0u;

        VK_CHECK(instHelper.vki.getPhysicalDeviceSurfacePresentModes2EXT(physicalDevices[deviceNdx], &nullSurfaceInfo,
                                                                         &numModesNull, nullptr));

        if (numModesNull == 0u)
            continue;

        vector<VkPresentModeKHR> modesNull(numModesNull);

        VK_CHECK(instHelper.vki.getPhysicalDeviceSurfacePresentModes2EXT(physicalDevices[deviceNdx], &nullSurfaceInfo,
                                                                         &numModesNull, &modesNull[0]));

        for (uint32_t i = 0; i < modesNull.size(); i++)
        {
            if (std::find(validPresentModes.begin(), validPresentModes.end(), modesNull[i]) == validPresentModes.end())
            {
                std::string error_string =
                    std::string("Present mode mismatch with mode: ") + getPresentModeKHRName(modesNull[i]);
                results.fail(error_string);
                break;
            }
        }
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

void checkQuerySurfaceFormats2Support(Context &context, Type wsiType)
{
    commonCheckSupport(context, wsiType);
    context.requireInstanceFunctionality("VK_KHR_get_surface_capabilities2");
    context.requireInstanceFunctionality("VK_GOOGLE_surfaceless_query");
}

tcu::TestStatus querySurfaceFormats2TestSurfaceless(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const vector<std::string> extensions({"VK_KHR_get_surface_capabilities2", "VK_GOOGLE_surfaceless_query"});
    const InstanceHelper instHelper(context, wsiType, extensions);
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const VkSurfaceKHR nullSurface                 = VK_NULL_HANDLE;
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);

    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        if (isSupportedByAnyQueue(instHelper.vki, physicalDevices[deviceNdx], *surface))
        {
            const VkPhysicalDeviceSurfaceInfo2KHR surfaceInfo = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR,
                                                                 nullptr, *surface};
            const VkPhysicalDeviceSurfaceInfo2KHR nullSurfaceInfo = {
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR, nullptr, nullSurface};
            uint32_t numFormatsSurface = 0;
            uint32_t numFormatsNull    = 0;

            VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceFormats2KHR(physicalDevices[deviceNdx], &surfaceInfo,
                                                                        &numFormatsSurface, nullptr));
            VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceFormats2KHR(physicalDevices[deviceNdx], &nullSurfaceInfo,
                                                                        &numFormatsNull, nullptr));

            if (numFormatsSurface != numFormatsNull)
            {
                results.fail("Number of formats do not match");
                continue;
            }

            if (numFormatsSurface > 0)
            {
                vector<VkSurfaceFormat2KHR> formatsSurface(numFormatsSurface + 1);
                vector<VkSurfaceFormat2KHR> formatsNull(numFormatsSurface + 1);

                for (size_t ndx = 0; ndx < formatsSurface.size(); ++ndx)
                {
                    formatsSurface[ndx].sType = VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR;
                    formatsSurface[ndx].pNext = nullptr;
                    formatsNull[ndx].sType    = VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR;
                    formatsNull[ndx].pNext    = nullptr;
                }

                VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceFormats2KHR(physicalDevices[deviceNdx], &surfaceInfo,
                                                                            &numFormatsSurface, &formatsSurface[0]));
                VK_CHECK(instHelper.vki.getPhysicalDeviceSurfaceFormats2KHR(
                    physicalDevices[deviceNdx], &nullSurfaceInfo, &numFormatsSurface, &formatsNull[0]));

                formatsSurface.pop_back();
                formatsNull.pop_back();

                for (uint32_t i = 0; i < numFormatsSurface; i++)
                {
                    if (formatsSurface[i].surfaceFormat != formatsNull[i].surfaceFormat)
                    {
                        results.fail("Surface formats do not match");
                    }
                }
            }
        }
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

tcu::TestStatus querySurfacePresentModesTest(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const InstanceHelper instHelper(context, wsiType);
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);

    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        if (isSupportedByAnyQueue(instHelper.vki, physicalDevices[deviceNdx], *surface))
        {
            uint32_t numModes = 0;

            VK_CHECK(instHelper.vki.getPhysicalDeviceSurfacePresentModesKHR(physicalDevices[deviceNdx], *surface,
                                                                            &numModes, nullptr));

            vector<VkPresentModeKHR> modes(numModes + 1);

            if (numModes > 0)
            {
                const uint32_t numModesOrig = numModes;

                // check if below call properly overwrites mode count
                numModes++;

                VK_CHECK(instHelper.vki.getPhysicalDeviceSurfacePresentModesKHR(physicalDevices[deviceNdx], *surface,
                                                                                &numModes, &modes[0]));

                if ((size_t)numModes != numModesOrig)
                    TCU_FAIL("Mode count changed between calls");
            }

            modes.pop_back();

            log << TestLog::Message << "Device " << deviceNdx << ": " << tcu::formatArray(modes.begin(), modes.end())
                << TestLog::EndMessage;

            validateSurfacePresentModes(results, wsiType, modes);
            CheckPhysicalDeviceSurfacePresentModesIncompleteResult()(
                results, instHelper.vki, physicalDevices[deviceNdx], *surface, modes.size());
        }
        // else skip query as surface is not supported by the device
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

void checkDeprecatedExtensionGoogleSurfacelessQuery(const vk::InstanceInterface &vk, VkPhysicalDevice physicalDevice,
                                                    VkSurfaceKHR surface, tcu::ResultCollector &result)
{
    const VkSurfaceKHR nullSurface = VK_NULL_HANDLE;

    if (isSupportedByAnyQueue(vk, physicalDevice, surface))
    {
        uint32_t numModesSurface = 0;
        uint32_t numModesNull    = 0;

        VK_CHECK(vk.getPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &numModesSurface, nullptr));
        VK_CHECK(vk.getPhysicalDeviceSurfacePresentModesKHR(physicalDevice, nullSurface, &numModesNull, nullptr));

        if (numModesNull == 0)
            return;

        // Actual surface needs to have at least the amount of modes that null surface has
        if (numModesSurface < numModesNull)
        {
            result.fail("Number of modes does not match");
            return;
        }

        vector<VkPresentModeKHR> modesSurface(numModesSurface);
        vector<VkPresentModeKHR> modesNull(numModesNull);

        VK_CHECK(
            vk.getPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &numModesSurface, &modesSurface[0]));
        VK_CHECK(vk.getPhysicalDeviceSurfacePresentModesKHR(physicalDevice, nullSurface, &numModesNull, &modesNull[0]));

        // All modes present in null surface should also be present in actual surface
        for (uint32_t i = 0; i < modesNull.size(); i++)
        {
            if (std::find(modesSurface.begin(), modesSurface.end(), modesNull[i]) == modesSurface.end())
            {
                std::string error_string =
                    std::string("Present mode mismatch with mode: ") + getPresentModeKHRName(modesNull[i]);
                result.fail(error_string);
                break;
            }
        }
    }
}

void checkExtensionGoogleSurfacelessQuery(const vk::InstanceInterface &vk, VkPhysicalDevice physicalDevice,
                                          tcu::ResultCollector &result)
{
    const VkSurfaceKHR nullSurface = VK_NULL_HANDLE;
    const vector<VkPresentModeKHR> validPresentModes{VK_PRESENT_MODE_FIFO_KHR,
                                                     VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR,
                                                     VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR};

    uint32_t numModesNull = 0;
    VK_CHECK(vk.getPhysicalDeviceSurfacePresentModesKHR(physicalDevice, nullSurface, &numModesNull, nullptr));

    if (numModesNull == 0u)
        return;

    vector<VkPresentModeKHR> modesNull(numModesNull);

    VK_CHECK(vk.getPhysicalDeviceSurfacePresentModesKHR(physicalDevice, nullSurface, &numModesNull, &modesNull[0]));

    for (uint32_t i = 0; i < modesNull.size(); i++)
    {
        if (std::find(validPresentModes.begin(), validPresentModes.end(), modesNull[i]) == validPresentModes.end())
        {
            std::string error_string =
                std::string("Present mode mismatch with mode: ") + getPresentModeKHRName(modesNull[i]);
            result.fail(error_string);
            break;
        }
    }
}

tcu::TestStatus querySurfacePresentModesTestSurfaceless(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const std::string extensionName = "VK_GOOGLE_surfaceless_query";
    const InstanceHelper instHelper(context, wsiType, vector<string>(1, extensionName), nullptr);
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<vk::VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType,
                                                         native.getDisplay(), native.getWindow(),
                                                         context.getTestContext().getCommandLine()));

    uint32_t extensionVersion = 1u;

    // Get "VK_GOOGLE_surfaceless_query" extension's spec version
    {
        uint32_t propertyCount = 0u;
        std::vector<vk::VkExtensionProperties> extensionsProperties;
        vk::VkResult extensionResult;

        extensionResult =
            context.getPlatformInterface().enumerateInstanceExtensionProperties(nullptr, &propertyCount, nullptr);
        if (extensionResult != vk::VK_SUCCESS)
            return tcu::TestStatus(QP_TEST_RESULT_FAIL,
                                   "Failed to retrieve spec version for extension " + extensionName);

        extensionsProperties.resize(propertyCount);

        extensionResult = context.getPlatformInterface().enumerateInstanceExtensionProperties(
            nullptr, &propertyCount, extensionsProperties.data());
        if (extensionResult != vk::VK_SUCCESS)
            return tcu::TestStatus(QP_TEST_RESULT_FAIL,
                                   "Failed to retrieve spec version for extension " + extensionName);

        for (const auto &property : extensionsProperties)
        {
            if (property.extensionName == extensionName)
            {
                extensionVersion = property.specVersion;
                break;
            }
        }
    }

    log << TestLog::Message << "Checking spec version " << extensionVersion << " for VK_GOOGLE_surfaceless_query"
        << TestLog::EndMessage;

    const bool checkDeprecatedVersion              = extensionVersion < 2;
    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);
    for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
    {
        if (checkDeprecatedVersion)
            checkDeprecatedExtensionGoogleSurfacelessQuery(instHelper.vki, physicalDevices[deviceNdx], *surface,
                                                           results);
        else
            checkExtensionGoogleSurfacelessQuery(instHelper.vki, physicalDevices[deviceNdx], results);
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

void checkDevGroupSurfacePresentSupport(Context &context, Type wsiType)
{
    commonCheckSupport(context, wsiType);
    context.requireInstanceFunctionality("VK_KHR_device_group_creation");

    context.requireDeviceFunctionality("VK_KHR_device_group");
    context.requireDeviceFunctionality("VK_KHR_swapchain");
}

tcu::TestStatus queryDevGroupSurfacePresentCapabilitiesTest(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    const InstanceHelper instHelper(context, wsiType, vector<string>(1, string("VK_KHR_device_group_creation")));
    const float queuePriority       = 1.0f;
    const tcu::CommandLine &cmdLine = context.getTestContext().getCommandLine();
    const uint32_t devGroupIdx      = cmdLine.getVKDeviceGroupId() - 1;
    const uint32_t deviceIdx        = context.getTestContext().getCommandLine().getVKDeviceId() - 1u;
    const VkDeviceGroupPresentModeFlagsKHR requiredFlag = VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR;
    const VkDeviceGroupPresentModeFlagsKHR maxValidFlag =
        VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR | VK_DEVICE_GROUP_PRESENT_MODE_REMOTE_BIT_KHR |
        VK_DEVICE_GROUP_PRESENT_MODE_SUM_BIT_KHR | VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_MULTI_DEVICE_BIT_KHR;
    uint8_t buffer[sizeof(VkDeviceGroupPresentCapabilitiesKHR) + GUARD_SIZE];
    uint32_t queueFamilyIndex = 0;
    VkDeviceGroupPresentCapabilitiesKHR *presentCapabilities;

    std::vector<const char *> deviceExtensions{"VK_KHR_swapchain"};
    if (!isCoreDeviceExtension(context.getUsedApiVersion(), "VK_KHR_device_group"))
        deviceExtensions.push_back("VK_KHR_device_group");

    const vector<VkPhysicalDeviceGroupProperties> deviceGroupProps =
        enumeratePhysicalDeviceGroups(instHelper.vki, instHelper.instance);

    if (devGroupIdx >= deviceGroupProps.size())
        TCU_THROW(NotSupportedError, "Requested device group is not available");
    if (deviceIdx >= deviceGroupProps[devGroupIdx].physicalDeviceCount)
        TCU_THROW(NotSupportedError, "Requested device is not available in the device group");

    const std::vector<VkQueueFamilyProperties> queueProps = getPhysicalDeviceQueueFamilyProperties(
        instHelper.vki, deviceGroupProps[devGroupIdx].physicalDevices[deviceIdx]);
    for (size_t queueNdx = 0; queueNdx < queueProps.size(); queueNdx++)
    {
        if (queueProps[queueNdx].queueFlags & VK_QUEUE_GRAPHICS_BIT)
            queueFamilyIndex = (uint32_t)queueNdx;
    }
    const VkDeviceQueueCreateInfo deviceQueueCreateInfo = {
        VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, //type
        nullptr,                                    //pNext
        (VkDeviceQueueCreateFlags)0u,               //flags
        queueFamilyIndex,                           //queueFamilyIndex;
        1u,                                         //queueCount;
        &queuePriority,                             //pQueuePriorities;
    };
    const VkDeviceGroupDeviceCreateInfo deviceGroupInfo = {
        VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO_KHR, //stype
        nullptr,                                               //pNext
        deviceGroupProps[devGroupIdx].physicalDeviceCount,     //physicalDeviceCount
        deviceGroupProps[devGroupIdx].physicalDevices          //physicalDevices
    };

    const VkDeviceCreateInfo deviceCreateInfo = {
        VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,                        //sType;
        &deviceGroupInfo,                                            //pNext;
        (VkDeviceCreateFlags)0u,                                     //flags
        1,                                                           //queueRecordCount;
        &deviceQueueCreateInfo,                                      //pRequestedQueues;
        0,                                                           //layerCount;
        nullptr,                                                     //ppEnabledLayerNames;
        uint32_t(deviceExtensions.size()),                           //enabledExtensionCount;
        (deviceExtensions.empty() ? nullptr : &deviceExtensions[0]), //ppEnabledExtensionNames;
        nullptr,                                                     //pEnabledFeatures;
    };

    const DeviceWrapper deviceGroup = instHelper.instance.createCustomDevice(
        deviceGroupProps[devGroupIdx].physicalDevices[deviceIdx], &deviceCreateInfo);
    const DeviceInterface &vk = deviceGroup.getDriver();

    presentCapabilities = reinterpret_cast<VkDeviceGroupPresentCapabilitiesKHR *>(buffer);
    std::memset(buffer, GUARD_VALUE, sizeof(buffer));
    presentCapabilities->sType = VK_STRUCTURE_TYPE_DEVICE_GROUP_PRESENT_CAPABILITIES_KHR;
    presentCapabilities->pNext = nullptr;
    VK_CHECK(vk.getDeviceGroupPresentCapabilitiesKHR(deviceGroup, presentCapabilities));

    // Guard check
    for (int32_t ndx = 0; ndx < GUARD_SIZE; ndx++)
    {
        if (buffer[ndx + sizeof(VkDeviceGroupPresentCapabilitiesKHR)] != GUARD_VALUE)
        {
            log << TestLog::Message << "deviceGroupPresentCapabilities - Guard offset " << ndx << " not valid"
                << TestLog::EndMessage;
            return tcu::TestStatus::fail("deviceGroupPresentCapabilities buffer overflow");
        }
    }

    // Check each physical device can present on itself
    for (size_t physDevIdx = 0; physDevIdx < VK_MAX_DEVICE_GROUP_SIZE; physDevIdx++)
    {
        if (presentCapabilities->presentMask[physDevIdx])
            if (!((1 << physDevIdx) & (presentCapabilities->presentMask[physDevIdx])))
                return tcu::TestStatus::fail(
                    "deviceGroupPresentCapabilities, device can not present on itself, invalid present mask");
    }

    // Check if flags are valid
    if ((!(presentCapabilities->modes & requiredFlag)) || presentCapabilities->modes > maxValidFlag)
        return tcu::TestStatus::fail("deviceGroupPresentCapabilities flag not valid");

    return tcu::TestStatus::pass("Querying deviceGroup present capabilities succeeded");
}

tcu::TestStatus queryDevGroupSurfacePresentModesTest(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);
    const InstanceHelper instHelper(context, wsiType, vector<string>(1, string("VK_KHR_device_group_creation")));
    const NativeObjects native(context, instHelper.supportedExtensions, wsiType);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, native.getDisplay(),
                                                     native.getWindow(), context.getTestContext().getCommandLine()));
    const float queuePriority       = 1.0f;
    const tcu::CommandLine &cmdLine = context.getTestContext().getCommandLine();
    const uint32_t devGroupIdx      = cmdLine.getVKDeviceGroupId() - 1;
    const uint32_t deviceIdx        = context.getTestContext().getCommandLine().getVKDeviceId() - 1u;
    const VkDeviceGroupPresentModeFlagsKHR requiredFlag = VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR;
    const VkDeviceGroupPresentModeFlagsKHR maxValidFlag =
        VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR | VK_DEVICE_GROUP_PRESENT_MODE_REMOTE_BIT_KHR |
        VK_DEVICE_GROUP_PRESENT_MODE_SUM_BIT_KHR | VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_MULTI_DEVICE_BIT_KHR;
    VkResult result = VK_SUCCESS;
    uint8_t buffer[sizeof(VkDeviceGroupPresentModeFlagsKHR) + GUARD_SIZE];
    uint32_t rectCount           = 0;
    uint32_t incompleteRectCount = 0;
    uint32_t queueFamilyIndex    = 0;
    VkRect2D *presentRectangles;
    VkDeviceGroupPresentModeFlagsKHR *presentModeFlags;
    vector<uint8_t> rectanglesBuffer;

    std::vector<const char *> deviceExtensions{"VK_KHR_swapchain"};
    if (!isCoreDeviceExtension(context.getUsedApiVersion(), "VK_KHR_device_group"))
        deviceExtensions.push_back("VK_KHR_device_group");

    const vector<VkPhysicalDeviceGroupProperties> deviceGroupProps =
        enumeratePhysicalDeviceGroups(instHelper.vki, instHelper.instance);

    if (devGroupIdx >= deviceGroupProps.size())
        TCU_THROW(NotSupportedError, "Requested device group is not available");
    if (deviceIdx >= deviceGroupProps[devGroupIdx].physicalDeviceCount)
        TCU_THROW(NotSupportedError, "Requested device is not available in the device group");

    const std::vector<VkQueueFamilyProperties> queueProps = getPhysicalDeviceQueueFamilyProperties(
        instHelper.vki, deviceGroupProps[devGroupIdx].physicalDevices[deviceIdx]);
    for (size_t queueNdx = 0; queueNdx < queueProps.size(); queueNdx++)
    {
        if (queueProps[queueNdx].queueFlags & VK_QUEUE_GRAPHICS_BIT)
            queueFamilyIndex = (uint32_t)queueNdx;
    }
    const VkDeviceQueueCreateInfo deviceQueueCreateInfo = {
        VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, //type
        nullptr,                                    //pNext
        (VkDeviceQueueCreateFlags)0u,               //flags
        queueFamilyIndex,                           //queueFamilyIndex;
        1u,                                         //queueCount;
        &queuePriority,                             //pQueuePriorities;
    };
    const VkDeviceGroupDeviceCreateInfo deviceGroupInfo = {
        VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO_KHR, //stype
        nullptr,                                               //pNext
        deviceGroupProps[devGroupIdx].physicalDeviceCount,     //physicalDeviceCount
        deviceGroupProps[devGroupIdx].physicalDevices          //physicalDevices
    };

    const VkDeviceCreateInfo deviceCreateInfo = {
        VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,                        //sType;
        &deviceGroupInfo,                                            //pNext;
        (VkDeviceCreateFlags)0u,                                     //flags
        1,                                                           //queueRecordCount;
        &deviceQueueCreateInfo,                                      //pRequestedQueues;
        0,                                                           //layerCount;
        nullptr,                                                     //ppEnabledLayerNames;
        uint32_t(deviceExtensions.size()),                           //enabledExtensionCount;
        (deviceExtensions.empty() ? nullptr : &deviceExtensions[0]), //ppEnabledExtensionNames;
        nullptr,                                                     //pEnabledFeatures;
    };

    const DeviceWrapper deviceGroup = instHelper.instance.createCustomDevice(
        deviceGroupProps[devGroupIdx].physicalDevices[deviceIdx], &deviceCreateInfo);
    const DeviceInterface &vk = deviceGroup.getDriver();
    presentModeFlags          = reinterpret_cast<VkDeviceGroupPresentModeFlagsKHR *>(buffer);
    std::memset(buffer, GUARD_VALUE, sizeof(buffer));

    VK_CHECK(vk.getDeviceGroupSurfacePresentModesKHR(deviceGroup, *surface, presentModeFlags));

    // Guard check
    for (int32_t ndx = 0; ndx < GUARD_SIZE; ndx++)
    {
        if (buffer[ndx + sizeof(VkDeviceGroupPresentModeFlagsKHR)] != GUARD_VALUE)
        {
            log << TestLog::Message << "queryDevGroupSurfacePresentModesTest - Guard offset " << ndx << " not valid"
                << TestLog::EndMessage;
            return tcu::TestStatus::fail("queryDevGroupSurfacePresentModesTest buffer overflow");
        }
    }

    // Check if flags are valid
    if ((!(*presentModeFlags & requiredFlag)) || *presentModeFlags > maxValidFlag)
        return tcu::TestStatus::fail("queryDevGroupSurfacePresentModesTest flag not valid");

    // getPhysicalDevicePresentRectanglesKHR is supported only when VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_MULTI_DEVICE_BIT_KHR is set
    if ((*presentModeFlags & VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_MULTI_DEVICE_BIT_KHR))
    {
        for (size_t physDevIdx = 0; physDevIdx < deviceGroupProps[devGroupIdx].physicalDeviceCount; physDevIdx++)
        {
            VK_CHECK(instHelper.vki.getPhysicalDevicePresentRectanglesKHR(
                deviceGroupProps[devGroupIdx].physicalDevices[physDevIdx], *surface, &rectCount, nullptr));
            rectanglesBuffer.resize(sizeof(VkRect2D) * rectCount + GUARD_SIZE);
            presentRectangles = reinterpret_cast<VkRect2D *>(rectanglesBuffer.data());
            std::memset(rectanglesBuffer.data(), GUARD_VALUE, rectanglesBuffer.size());

            VK_CHECK(instHelper.vki.getPhysicalDevicePresentRectanglesKHR(
                deviceGroupProps[devGroupIdx].physicalDevices[physDevIdx], *surface, &rectCount, presentRectangles));

            // Guard check
            for (int32_t ndx = 0; ndx < GUARD_SIZE; ndx++)
            {
                if (rectanglesBuffer[ndx + sizeof(VkRect2D) * rectCount] != GUARD_VALUE)
                {
                    log << TestLog::Message << "getPhysicalDevicePresentRectanglesKHR - Guard offset " << ndx
                        << " not valid" << TestLog::EndMessage;
                    return tcu::TestStatus::fail("getPhysicalDevicePresentRectanglesKHR buffer overflow");
                }
            }

            // Check rectangles do not overlap
            for (size_t rectIdx1 = 0; rectIdx1 < rectCount; rectIdx1++)
            {
                for (size_t rectIdx2 = 0; rectIdx2 < rectCount; rectIdx2++)
                {
                    if (rectIdx1 != rectIdx2)
                    {
                        uint32_t rectATop  = presentRectangles[rectIdx1].offset.y;
                        uint32_t rectALeft = presentRectangles[rectIdx1].offset.x;
                        uint32_t rectABottom =
                            presentRectangles[rectIdx1].offset.y + presentRectangles[rectIdx1].extent.height;
                        uint32_t rectARight =
                            presentRectangles[rectIdx1].offset.x + presentRectangles[rectIdx1].extent.width;

                        uint32_t rectBTop  = presentRectangles[rectIdx2].offset.y;
                        uint32_t rectBLeft = presentRectangles[rectIdx2].offset.x;
                        uint32_t rectBBottom =
                            presentRectangles[rectIdx2].offset.y + presentRectangles[rectIdx2].extent.height;
                        uint32_t rectBRight =
                            presentRectangles[rectIdx2].offset.x + presentRectangles[rectIdx2].extent.width;

                        if (rectALeft < rectBRight && rectARight > rectBLeft && rectATop < rectBBottom &&
                            rectABottom > rectBTop)
                            return tcu::TestStatus::fail("getPhysicalDevicePresentRectanglesKHR rectangles overlap");
                    }
                }
            }

            // Check incomplete
            incompleteRectCount = rectCount / 2;
            result              = instHelper.vki.getPhysicalDevicePresentRectanglesKHR(
                deviceGroupProps[devGroupIdx].physicalDevices[physDevIdx], *surface, &incompleteRectCount,
                presentRectangles);
            results.check(result == VK_INCOMPLETE, "Expected VK_INCOMPLETE");
        }
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

tcu::TestStatus createSurfaceInitialSizeTest(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const InstanceHelper instHelper(context, wsiType);

    const UniquePtr<Display> nativeDisplay(NativeObjects::createDisplay(
        context.getTestContext().getPlatform().getVulkanPlatform(), instHelper.supportedExtensions, wsiType));

    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);
    const UVec2 sizes[]                            = {UVec2(64, 64), UVec2(124, 119), UVec2(256, 512)};

    DE_ASSERT(getPlatformProperties(wsiType).features & PlatformProperties::FEATURE_INITIAL_WINDOW_SIZE);

    for (int sizeNdx = 0; sizeNdx < DE_LENGTH_OF_ARRAY(sizes); ++sizeNdx)
    {
        const UVec2 &testSize = sizes[sizeNdx];
        const UniquePtr<Window> nativeWindow(NativeObjects::createWindow(*nativeDisplay, tcu::just(testSize)));
        const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, *nativeDisplay,
                                                         *nativeWindow, context.getTestContext().getCommandLine()));

        for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
        {
            if (isSupportedByAnyQueue(instHelper.vki, physicalDevices[deviceNdx], *surface))
            {
                const VkSurfaceCapabilitiesKHR capabilities =
                    getPhysicalDeviceSurfaceCapabilities(instHelper.vki, physicalDevices[deviceNdx], *surface);

                // \note Assumes that surface size is NOT set by swapchain if initial window size is honored by platform
                results.check(capabilities.currentExtent.width == testSize.x() &&
                                  capabilities.currentExtent.height == testSize.y(),
                              "currentExtent " + de::toString(capabilities.currentExtent) +
                                  " doesn't match requested size " + de::toString(testSize));
            }
        }
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

tcu::TestStatus resizeSurfaceTest(Context &context, Type wsiType)
{
    tcu::TestLog &log = context.getTestContext().getLog();
    tcu::ResultCollector results(log);

    const InstanceHelper instHelper(context, wsiType);

    const UniquePtr<Display> nativeDisplay(NativeObjects::createDisplay(
        context.getTestContext().getPlatform().getVulkanPlatform(), instHelper.supportedExtensions, wsiType));
    UniquePtr<Window> nativeWindow(NativeObjects::createWindow(*nativeDisplay, tcu::Nothing));

    const vector<VkPhysicalDevice> physicalDevices = enumeratePhysicalDevices(instHelper.vki, instHelper.instance);
    const Unique<VkSurfaceKHR> surface(createSurface(instHelper.vki, instHelper.instance, wsiType, *nativeDisplay,
                                                     *nativeWindow, context.getTestContext().getCommandLine()));

    const UVec2 sizes[] = {UVec2(64, 64), UVec2(124, 119), UVec2(256, 512)};

    DE_ASSERT(getPlatformProperties(wsiType).features & PlatformProperties::FEATURE_RESIZE_WINDOW);

    for (int sizeNdx = 0; sizeNdx < DE_LENGTH_OF_ARRAY(sizes); ++sizeNdx)
    {
        const UVec2 testSize = sizes[sizeNdx];

        try
        {
            nativeWindow->resize(testSize);
        }
        catch (const tcu::Exception &e)
        {
            // Make sure all exception types result in a test failure
            results.fail(e.getMessage());
        }

        for (size_t deviceNdx = 0; deviceNdx < physicalDevices.size(); ++deviceNdx)
        {
            if (isSupportedByAnyQueue(instHelper.vki, physicalDevices[deviceNdx], *surface))
            {
                const VkSurfaceCapabilitiesKHR capabilities =
                    getPhysicalDeviceSurfaceCapabilities(instHelper.vki, physicalDevices[deviceNdx], *surface);

                // \note Assumes that surface size is NOT set by swapchain if initial window size is honored by platform
                results.check(capabilities.currentExtent.width == testSize.x() &&
                                  capabilities.currentExtent.height == testSize.y(),
                              "currentExtent " + de::toString(capabilities.currentExtent) +
                                  " doesn't match requested size " + de::toString(testSize));
            }
        }
    }

    return tcu::TestStatus(results.getResult(), results.getMessage());
}

tcu::TestStatus destroyNullHandleSurfaceTest(Context &context, Type wsiType)
{
    const InstanceHelper instHelper(context, wsiType);
    const VkSurfaceKHR nullHandle = VK_NULL_HANDLE;

    // Default allocator
    instHelper.vki.destroySurfaceKHR(instHelper.instance, nullHandle, nullptr);

    // Custom allocator
    {
        AllocationCallbackRecorder recordingAllocator(getSystemAllocator(), 1u);

        instHelper.vki.destroySurfaceKHR(instHelper.instance, nullHandle, recordingAllocator.getCallbacks());

        if (recordingAllocator.getNumRecords() != 0u)
            return tcu::TestStatus::fail("Implementation allocated/freed the memory");
    }

    return tcu::TestStatus::pass("Destroying a VK_NULL_HANDLE surface has no effect");
}

} // namespace

void createSurfaceTests(tcu::TestCaseGroup *testGroup, vk::wsi::Type wsiType)
{
    const PlatformProperties &platformProperties = getPlatformProperties(wsiType);

    // Create surface
    addFunctionCase(testGroup, "create", commonCheckSupport, createSurfaceTest, wsiType);
    // Create surface with custom allocator
    addFunctionCase(testGroup, "create_custom_allocator", commonCheckSupport, createSurfaceCustomAllocatorTest,
                    wsiType);
    // Create surface with simulating OOM
    addFunctionCase(testGroup, "create_simulate_oom", commonCheckSupport, createSurfaceSimulateOOMTest, wsiType);
    // Query surface support
    addFunctionCase(testGroup, "query_support", commonCheckSupport, querySurfaceSupportTest, wsiType);
    // Query native presentation support
    addFunctionCase(testGroup, "query_presentation_support", checkPresentationTestSupport, queryPresentationSupportTest,
                    wsiType);
    // Query surface capabilities
    addFunctionCase(testGroup, "query_capabilities", commonCheckSupport, querySurfaceCapabilitiesTest, wsiType);
    // Query extended surface capabilities
    addFunctionCase(testGroup, "query_capabilities2", checkQuerySurfaceCapabilities2Support,
                    querySurfaceCapabilities2Test, wsiType);
    // Query extended surface capabilities with extended flags
    addFunctionCase(testGroup, "query_capabilities2_extended_flags", checkQuerySurfaceCapabilities2Support,
                    querySurfaceCapabilities2ExtendedFlagsTest, wsiType);
    // Query protected surface capabilities
    addFunctionCase(testGroup, "query_protected_capabilities", checkQuerySurfaceProtectedCapabilitiesSupport,
                    querySurfaceProtectedCapabilitiesTest, wsiType);
    // Query and check available surface counters
    addFunctionCase(testGroup, "query_surface_counters", checkQuerySurfaceCounterSupport, querySurfaceCounterTest,
                    wsiType);
    // Query surface formats
    addFunctionCase(testGroup, "query_formats", commonCheckSupport, querySurfaceFormatsTest, wsiType);
    // Query extended surface formats
    addFunctionCase(testGroup, "query_formats2", checkQuerySurfaceCapabilities2Support, querySurfaceFormats2Test,
                    wsiType);
    // Query surface present modes
    addFunctionCase(testGroup, "query_present_modes", commonCheckSupport, querySurfacePresentModesTest, wsiType);
    // Query extended surface present modes
    addFunctionCase(testGroup, "query_present_modes2", checkFullScreenExclusiveSupport, querySurfacePresentModes2Test,
                    wsiType);
    // Query surface present modes capabilities in device groups
    addFunctionCase(testGroup, "query_devgroup_present_capabilities", checkDevGroupSurfacePresentSupport,
                    queryDevGroupSurfacePresentCapabilitiesTest, wsiType);
    // Query surface present modes for device groups
    addFunctionCase(testGroup, "query_devgroup_present_modes", checkDevGroupSurfacePresentSupport,
                    queryDevGroupSurfacePresentModesTest, wsiType);
    // Destroy VK_NULL_HANDLE surface
    addFunctionCase(testGroup, "destroy_null_handle", commonCheckSupport, destroyNullHandleSurfaceTest, wsiType);

    if ((platformProperties.features & PlatformProperties::FEATURE_INITIAL_WINDOW_SIZE) != 0)
        // Create surface with initial window size set
        addFunctionCase(testGroup, "initial_size", commonCheckSupport, createSurfaceInitialSizeTest, wsiType);

    if ((platformProperties.features & PlatformProperties::FEATURE_RESIZE_WINDOW) != 0)
        // Resize window and surface
        addFunctionCase(testGroup, "resize", commonCheckSupport, resizeSurfaceTest, wsiType);

    // Query surface formats without surface
    addFunctionCase(testGroup, "query_formats_surfaceless", checkGoogleSurfacelessQuerySupport,
                    querySurfaceFormatsTestSurfaceless, wsiType);
    // Query surface present modes without surface
    addFunctionCase(testGroup, "query_present_modes_surfaceless", checkGoogleSurfacelessQuerySupport,
                    querySurfacePresentModesTestSurfaceless, wsiType);
    // Query extended surface present modes without surface
    addFunctionCase(testGroup, "query_present_modes2_surfaceless", checkQuerySurfacePresentModes2Support,
                    querySurfacePresentModes2TestSurfaceless, wsiType);
    // Query extended surface formats without surface
    addFunctionCase(testGroup, "query_formats2_surfaceless", checkQuerySurfaceFormats2Support,
                    querySurfaceFormats2TestSurfaceless, wsiType);
}

} // namespace vkt::wsi
