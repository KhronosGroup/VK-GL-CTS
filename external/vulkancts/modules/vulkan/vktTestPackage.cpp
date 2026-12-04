/*-------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2015 Google Inc.
 * Copyright (c) 2023 LunarG, Inc.
 * Copyright (c) 2023 Nintendo
 * Copyright (c) 2024-2025 Arm Ltd.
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
 * \brief Vulkan Test Package
 *//*--------------------------------------------------------------------*/

#include "vktTestPackage.hpp"

#include "qpDebugOut.h"
#include "qpInfo.h"

#include "tcuPlatform.hpp"
#include "tcuTestCase.hpp"
#include "tcuTestLog.hpp"
#include "tcuCommandLine.hpp"
#include "tcuWaiverUtil.hpp"
#include "tcuTestHierarchyUtil.hpp"

#include "vkPlatform.hpp"
#include "vkPrograms.hpp"
#include "vkBinaryRegistry.hpp"
#include "vkShaderToSpirV.hpp"
#include "vkDebugReportUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkApiVersion.hpp"
#include "vkRenderDocUtil.hpp"
#include "vkResourceInterface.hpp"

#include "deUniquePtr.hpp"
#include "deSharedPtr.hpp"
#ifdef CTS_USES_VULKANSC
#include "deProcess.h"
#include "vksClient.hpp"
#include "vksIPC.hpp"
#endif // CTS_USES_VULKANSC

#include "vktTestGroupUtil.hpp"
#include "vktApiTests.hpp"
#include "vktPipelineTests.hpp"
#include "vktBindingModelTests.hpp"
#include "vktSpvAsmTests.hpp"
#include "vktShaderLibrary.hpp"
#include "vktRenderPassTests.hpp"
#include "vktMemoryTests.hpp"
#include "vktShaderRenderBuiltinVarTests.hpp"
#include "vktShaderRenderDerivateTests.hpp"
#include "vktShaderRenderDiscardTests.hpp"
#include "vktShaderRenderHelperInvocationTests.hpp"
#include "vktShaderRenderIndexingTests.hpp"
#include "vktShaderRenderInvarianceTests.hpp"
#include "vktShaderRenderLimitTests.hpp"
#include "vktShaderRenderLoopTests.hpp"
#include "vktShaderRenderMatrixTests.hpp"
#include "vktShaderRenderOperatorTests.hpp"
#include "vktShaderRenderReturnTests.hpp"
#include "vktShaderRenderStructTests.hpp"
#include "vktShaderRenderSwitchTests.hpp"
#include "vktShaderRenderTextureFunctionTests.hpp"
#include "vktShaderRenderTextureGatherTests.hpp"
#include "vktShaderBuiltinTests.hpp"
#include "vktOpaqueTypeIndexingTests.hpp"
#include "vktAtomicOperationTests.hpp"
#include "vktUniformBlockTests.hpp"
#include "vktDynamicStateTests.hpp"
#include "vktSSBOLayoutTests.hpp"
#include "vktQueryPoolTests.hpp"
#include "vktDrawTests.hpp"
#include "vktComputeTests.hpp"
#include "vktConditionalTests.hpp"
#include "vktImageTests.hpp"
#include "vktImageProcessingTests.hpp"
#include "vktInfoTests.hpp"
#include "vktWsiTests.hpp"
#include "vktSynchronizationTests.hpp"
#include "vktSparseResourcesTests.hpp"
#include "vktTessellationTests.hpp"
#include "vktRasterizationTests.hpp"
#include "vktClippingTests.hpp"
#include "vktFragmentOperationsTests.hpp"
#include "vktTextureTests.hpp"
#include "vktGeometryTests.hpp"
#include "vktRobustnessTests.hpp"
#include "vktMultiViewTests.hpp"
#include "vktSubgroupsTests.hpp"
#include "vktYCbCrTests.hpp"
#include "vktProtectedMemTests.hpp"
#include "vktDeviceGroupTests.hpp"
#include "vktMemoryModelTests.hpp"
#include "vktAmberGraphicsFuzzTests.hpp"
#include "vktAmberGlslTests.hpp"
#include "vktAmberDepthTests.hpp"
#include "vktAmberTestCase.hpp"
#include "vktImagelessFramebufferTests.hpp"
#include "vktTransformFeedbackTests.hpp"
#include "vktDescriptorIndexingTests.hpp"
#include "vktImagelessFramebufferTests.hpp"
#include "vktFragmentShaderInterlockTests.hpp"
#include "vktShaderClockTests.hpp"
#include "vktShaderExpectAssumeTests.hpp"
#include "vktShaderHelperInvocationsTests.hpp"
#include "vktModifiersTests.hpp"
#include "vktRayTracingTests.hpp"
#include "vktRayQueryTests.hpp"
#include "vktPostmortemTests.hpp"
#include "vktPostmortemShaderAbortTests.hpp"
#include "vktFragmentShadingRateTests.hpp"
#include "vktReconvergenceTests.hpp"
#include "vktMeshShaderTests.hpp"
#include "vktFragmentShadingBarycentricTests.hpp"
#include "vktShaderBFloat16Tests.hpp"
#include "vktVideoTests.hpp"

#ifdef CTS_USES_VULKANSC
#include "vktSafetyCriticalTests.hpp"
#endif // CTS_USES_VULKANSC
#include "vktShaderObjectTests.hpp"
#include "vktDGCTests.hpp"
#include "vktCooperativeVectorTests.hpp"
#include "vktTensorTests.hpp"
#include "vktDataGraphTests.hpp"

#include <vector>
#include <sstream>
#include <fstream>
#include <thread>

namespace vkt
{

using de::MovePtr;
using de::SharedPtr;
using de::UniquePtr;
using std::vector;
using tcu::TestLog;

class ContextManager;

// TestCaseExecutor

#ifdef CTS_USES_VULKANSC
struct DetailedSubprocessTestCount
{
    std::string testPattern;
    int testCount;
};
#endif // CTS_USES_VULKANSC

class TestCaseExecutor : public tcu::TestCaseExecutor
{
public:
    TestCaseExecutor(tcu::TestContext &testCtx);
    ~TestCaseExecutor(void);

    void init(tcu::TestCase *testCase, const std::string &path) override;
    void deinit(tcu::TestCase *testCase) override;

    tcu::TestNode::IterateResult iterate(tcu::TestCase *testCase) override;

    void deinitTestPackage(tcu::TestContext &testCtx) override;
    bool usesLocalStatus(tcu::TestContext &testContext) override;
    void updateGlobalStatus(tcu::TestRunStatus &status) override;
    void reportDurations(tcu::TestContext &testCtx, const std::string &packageName, const int64_t &duration,
                         const std::map<std::string, uint64_t> &groupsDurationTime) override;
    int getCurrentSubprocessCount(const std::string &casePath, int defaultSubprocessCount);
    de::SharedPtr<Context> getCurrentContext(tcu::TestCase *testCase) const;
    de::SharedPtr<Context> getDefaultContext() const;

private:
    void logUnusedShaders(tcu::TestCase *testCase);

    void runTestsInSubprocess(tcu::TestContext &testCtx);

    bool spirvVersionSupported(vk::SpirvVersion);

    vk::BinaryCollection m_progCollection;
    vk::BinaryRegistryReader m_prebuiltBinRegistry;

    const UniquePtr<vk::Library> m_library;
    SharedPtr<InstCaps> m_defaultInstCaps;
    SharedPtr<ContextManager> m_defaultContextManager;
    SharedPtr<ContextManager> m_contextManager;
    SharedPtr<Context> m_context;

    const UniquePtr<vk::RenderDocUtil> m_renderDoc;
    SharedPtr<vk::ResourceInterface> m_resourceInterface;
    vk::VkPhysicalDeviceProperties m_deviceProperties;
    tcu::WaiverUtil m_waiverMechanism;

    TestInstance *m_testInstance; //!< Current test case instance
    tcu::TestRunStatus m_status;

#ifdef CTS_USES_VULKANSC
    int m_subprocessCount;
    std::vector<std::string> m_testsForSubprocess;

    std::unique_ptr<vksc_server::ipc::Parent> m_parentIPC;
    std::vector<DetailedSubprocessTestCount> m_detailedSubprocessTestCount;
#endif // CTS_USES_VULKANSC
};

#ifdef CTS_USES_VULKANSC
static bool supressedWrite(int, const char *)
{
    return false;
}
static bool supressedWriteFtm(int, const char *, va_list)
{
    return false;
}
static bool openWrite(int type, const char *message)
{
    DE_UNREF(type);
    DE_UNREF(message);
    return true;
}
static bool openWriteFtm(int type, const char *format, va_list args)
{
    DE_UNREF(type);
    DE_UNREF(format);
    DE_UNREF(args);
    return true;
}
static void suppressStandardOutput()
{
    qpRedirectOut(supressedWrite, supressedWriteFtm);
}
static void restoreStandardOutput()
{
    qpRedirectOut(openWrite, openWriteFtm);
}
#endif // CTS_USES_VULKANSC

static MovePtr<vk::Library> createLibrary(tcu::TestContext &testCtx)
{
#ifdef DE_PLATFORM_USE_LIBRARY_TYPE
    return MovePtr<vk::Library>(testCtx.getPlatform().getVulkanPlatform().createLibrary(
        vk::Platform::LIBRARY_TYPE_VULKAN, testCtx.getCommandLine().getVkLibraryPath()));
#else
    return MovePtr<vk::Library>(
        testCtx.getPlatform().getVulkanPlatform().createLibrary(testCtx.getCommandLine().getVkLibraryPath()));
#endif
}

[[maybe_unused]] static vk::VkPhysicalDeviceProperties getPhysicalDeviceProperties(vkt::Context &context)
{
    const vk::InstanceInterface &vki          = context.getInstanceInterface();
    const vk::VkPhysicalDevice physicalDevice = context.getPhysicalDevice();

    vk::VkPhysicalDeviceProperties properties;
    vki.getPhysicalDeviceProperties(physicalDevice, &properties);
    return properties;
}

extern vk::VkPhysicalDeviceProperties getPhysicalDeviceProperties(de::SharedPtr<ContextManager> mgr);
extern uint32_t getUsedApiVersion(de::SharedPtr<ContextManager> mgr);

std::string trim(const std::string &original)
{
    static const std::string whiteSigns = " \t";
    const auto beg                      = original.find_first_not_of(whiteSigns);
    if (beg == std::string::npos)
        return std::string();
    const auto end = original.find_last_not_of(whiteSigns);
    return original.substr(beg, end - beg + 1);
}

TestCaseExecutor::TestCaseExecutor(tcu::TestContext &testCtx)
    : m_progCollection()
    , m_prebuiltBinRegistry(testCtx.getArchive(), "vulkan/prebuilt")
    , m_library(createLibrary(testCtx))
    , m_defaultInstCaps()
    , m_defaultContextManager()
    , m_contextManager()
    , m_context()
    , m_renderDoc(testCtx.getCommandLine().isRenderDocEnabled() ? MovePtr<vk::RenderDocUtil>(new vk::RenderDocUtil()) :
                                                                  MovePtr<vk::RenderDocUtil>(nullptr))
#if defined CTS_USES_VULKANSC
    , m_resourceInterface(new vk::ResourceInterfaceVKSC(testCtx))
#else
    , m_resourceInterface(new vk::ResourceInterfaceStandard(testCtx))
#endif // CTS_USES_VULKANSC
    , m_deviceProperties()
    , m_waiverMechanism()
    , m_testInstance(nullptr)
    , m_status()
#if defined CTS_USES_VULKANSC
    , m_subprocessCount(0)
#endif // CTS_USES_VULKANSC
{
#ifdef CTS_USES_VULKANSC
    std::vector<int> caseFraction = testCtx.getCommandLine().getCaseFraction();
    std::string jsonFileName;
    if (caseFraction.empty())
        jsonFileName = "pipeline_data.txt";
    else
        jsonFileName = "pipeline_data_" + std::to_string(caseFraction[0]) + ".txt";

    if (testCtx.getCommandLine().isSubProcess())
    {
        // Connect back to the parent's IPC listener on the port the parent selected and forwarded
        // to us via --deqp-ipc-port. The main process always injects this; a value of 0 means the
        // option is missing (e.g. subprocess mode was invoked manually), which cannot work.
        const int ipcPort = testCtx.getCommandLine().getIPCPort();
        if (ipcPort == 0)
            TCU_THROW(InternalError, "Subprocess started without --deqp-ipc-port; the IPC port is "
                                     "assigned and forwarded by the main process and must not be set manually");
        std::vector<uint8_t> input = vksc_server::ipc::Child{ipcPort}.GetFile(jsonFileName);
        m_resourceInterface->importData(input);
    }
    else
    {
        // The parent binds an OS-assigned ephemeral port; its actual value is forwarded to each
        // spawned subprocess (see runTestsInSubprocess), so concurrent deqp-vksc instances never
        // collide on a shared/fixed IPC port.
        m_parentIPC.reset(new vksc_server::ipc::Parent{});
    }

    // Load information about test tree branches that use subprocess test count other than default
    // Expected file format:
    if (!testCtx.getCommandLine().isSubProcess() &&
        !std::string(testCtx.getCommandLine().getSubprocessConfigFile()).empty())
    {
        std::ifstream iFile(testCtx.getCommandLine().getSubprocessConfigFile(), std::ios::in);
        if (!iFile)
            TCU_THROW(InternalError, (std::string("Missing config file defining number of tests: ") +
                                      testCtx.getCommandLine().getSubprocessConfigFile())
                                         .c_str());
        std::string line;
        while (std::getline(iFile, line))
        {
            if (line.empty())
                continue;
            std::size_t pos = line.find_first_of(',');
            if (pos == std::string::npos)
                continue;
            std::string testPattern, testNumber;
            std::copy(line.begin(), line.begin() + pos, std::back_inserter(testPattern));
            testPattern = trim(testPattern);
            std::copy(line.begin() + pos + 1, line.end(), std::back_inserter(testNumber));
            testNumber = trim(testNumber);
            if (testPattern.empty() || testNumber.empty())
                continue;
            std::istringstream is(testNumber);
            int testCount;
            if ((is >> testCount).fail())
                continue;
            m_detailedSubprocessTestCount.push_back(DetailedSubprocessTestCount{testPattern, testCount});
        }
        // sort test patterns
        std::sort(m_detailedSubprocessTestCount.begin(), m_detailedSubprocessTestCount.end(),
                  [](const DetailedSubprocessTestCount &lhs, const DetailedSubprocessTestCount &rhs)
                  { return lhs.testCount < rhs.testCount; });
    }

    // If we are provided with remote location
    if (!std::string(testCtx.getCommandLine().getServerAddress()).empty())
    {
        // Open connection with the server dedicated for standard output
        vksc_server::OpenRemoteStandardOutput(testCtx.getCommandLine().getServerAddress());

        if (!testCtx.getCommandLine().quietMode())
            restoreStandardOutput();
    }
#endif // CTS_USES_VULKANSC

    // The InstCaps constructor creates a temporary Vulkan instance to populate its fields,
    // including deviceVersion, which uses the determineDeviceVersions() function. To prevent
    // instantiation, a hint parameter was added to the constructor so that InstCaps can copy
    // the deviceVersion field, as it will have the same content for each newly created instance.
    // The created copy of m_defaultInstCaps will then be passed to the findCustomManager() function,
    // which creates a new instance based on the result of the TestCase::getInstanceCapabilitiesId() method.
    const InstCaps defaultInstCaps(m_library->getPlatformInterface(), InstCaps::DefInstId, nullptr, nullptr);
    m_defaultInstCaps =
        SharedPtr(new InstCaps(m_library->getPlatformInterface(), InstCaps::DefInstId, nullptr, &defaultInstCaps));
    const int maxCustomDevices =
        std::clamp(testCtx.getCommandLine().getMaxCustomDevices(), 1, std::numeric_limits<int>::max());
    m_defaultContextManager = ContextManager::create(m_library->getPlatformInterface(), testCtx.getCommandLine(),
                                                     m_resourceInterface, maxCustomDevices, *m_defaultInstCaps);

#ifdef CTS_USES_VULKANSC
    if (testCtx.getCommandLine().isSubProcess())
    {
        // Import pipeline cache data at a single point where the resource interface is also initialized as it
        // is a global singleton and therefore the import should only happen once
        m_resourceInterface->importPipelineCacheData(
            m_defaultContextManager->getPlatformInterface(), *m_defaultContextManager->getInstance(),
            *m_defaultContextManager->getInstanceDriver(), m_defaultContextManager->getPhysicalDevice());
    }
#endif

    m_defaultContextManager->createDefaultDevice(m_defaultContextManager, m_progCollection, testCtx);

    m_deviceProperties = getPhysicalDeviceProperties(m_defaultContextManager);

    tcu::SessionInfo sessionInfo(m_deviceProperties.vendorID, m_deviceProperties.deviceID,
                                 m_deviceProperties.deviceName, testCtx.getCommandLine().getInitialCmdLine());
#ifdef CTS_USES_VULKANSC
    const char *testname_prefix = "dEQP-VKSC";
#else
    const char *testname_prefix = "dEQP-VK";
#endif
    m_waiverMechanism.setup(testCtx.getCommandLine().getWaiverFileName(), testname_prefix, m_deviceProperties.vendorID,
                            m_deviceProperties.deviceID, sessionInfo);

#ifdef CTS_USES_VULKANSC
    if (!std::string(testCtx.getCommandLine().getServerAddress()).empty())
    {
        vksc_server::AppendRequest request;
        request.fileName = testCtx.getCommandLine().getLogFileName();

        std::ostringstream str;
        str << "#sessionInfo releaseName " << qpGetReleaseName() << std::endl;
        str << "#sessionInfo releaseId 0x" << std::hex << std::setw(8) << std::setfill('0') << qpGetReleaseId()
            << std::endl;
        str << "#sessionInfo targetName \"" << qpGetTargetName() << "\"" << std::endl;
        str << sessionInfo.get() << std::endl;
        str << "#beginSession" << std::endl;

        std::string output = str.str();
        request.data.assign(output.begin(), output.end());
        request.clear = true;
        vksc_server::StandardOutputServerSingleton()->SendRequest(request);
    }
    else
#endif // CTS_USES_VULKANSC
    {
        testCtx.getLog().writeSessionInfo(sessionInfo.get());
    }

#ifdef CTS_USES_VULKANSC
    m_resourceInterface->initApiVersion(defaultInstCaps.usedInstanceVersion);

    // Real Vulkan SC tests are performed in subprocess.
    // Tests run in main process are only used to collect data required by Vulkan SC.
    // That's why we turn off any output in main process and copy output from subprocess when subprocess tests are performed
    if (!testCtx.getCommandLine().isSubProcess())
    {
        suppressStandardOutput();
        testCtx.getLog().supressLogging(true);
    }
#endif // CTS_USES_VULKANSC
}

TestCaseExecutor::~TestCaseExecutor(void)
{
    delete m_testInstance;
}

void TestCaseExecutor::init(tcu::TestCase *testCase, const std::string &casePath)
{
    if (m_waiverMechanism.isOnWaiverList(casePath))
    {
#ifdef CTS_USES_VULKANSC
        m_testsForSubprocess.push_back(casePath);
#endif
        throw tcu::TestException("Waived test", QP_TEST_RESULT_WAIVER);
    }

    TestCase *vktCase = dynamic_cast<TestCase *>(testCase);
    if (!vktCase)
        TCU_THROW(InternalError, "Test node not an instance of vkt::TestCase");

    tcu::TestLog &log = testCase->getTestContext().getLog();

    // Some functions, such as checkSupport() or initDeviceCapabilities(), and especially
    // the function that creates a new device, may throw an exception. All messages, including
    // logging, are disabled while the test is being processed by the SC in the main process,
    // so in the event of an exception, control will immediately jump to the exception handler
    // without any information about the situation. To handle this, we put the test on the list
    // of tests to run in the subprocess before calling the functions that may throw an exception.
#ifdef CTS_USES_VULKANSC
    // Queues the test for execution in the subprocess. Factored out of onBeforeRunTestCase() so
    // that it can also be invoked when the test's context cannot be established - either its custom
    // instance or its device. Such a test must still be handed to the subprocess so that it reports
    // a result (typically NotSupported). Otherwise the case produces no result at all and silently
    // disappears from the run, which is indistinguishable from it never having been in the mustpass.
    bool queuedForSubprocess = false;
    auto queueForSubprocess  = [&]() -> void
    {
        if (queuedForSubprocess)
            return;
        queuedForSubprocess = true;

        const int currentSubprocessCount =
            getCurrentSubprocessCount(casePath, m_contextManager->getCommandLine().getSubprocessTestCount());
        if (m_subprocessCount && currentSubprocessCount != m_subprocessCount)
        {
            // The device and all of its child objects are recreated below,
            // so shared data should also be recreated
            tcu::resetSharedResources(testCase);

            runTestsInSubprocess(testCase->getTestContext());

            // Clean up data after performing tests in subprocess and prepare system for another batch of tests
            m_testsForSubprocess.clear();
            const vk::DeviceInterface &vkd = getDefaultContext()->getDeviceInterface();
            const vk::DeviceDriverSC *dds  = dynamic_cast<const vk::DeviceDriverSC *>(&vkd);
            if (dds == nullptr)
                TCU_THROW(InternalError, "Undefined device driver for Vulkan SC");
            dds->reset();
            m_resourceInterface->resetObjects();

            suppressStandardOutput();
            log.supressLogging(true);
        }
        m_subprocessCount = currentSubprocessCount;
        m_testsForSubprocess.push_back(casePath);

        // Keep the resource interface's notion of the current case in step with what was
        // just queued. On the normal path onBeforeRunTestCase() does this immediately after
        // queuing; doing it here as well keeps the exception paths consistent, and the call
        // is an idempotent assignment.
        m_resourceInterface->initTestCase(casePath);
    };
#else
    // Outside Vulkan SC there is no subprocess model: an exception thrown while establishing the
    // test's context propagates to the executor and is reported normally, so nothing needs queuing.
    // Defined as a no-op rather than #ifdef-ing each call site below.
    auto queueForSubprocess = []() -> void {};
#endif // CTS_USES_VULKANSC

    // findCustomManager() method may throw an exception, the assignment
    // below ensures that the m_contextManager variable will always have a value.
    // The m_defaultContextManager was introduced for compatibility with existing code.
    m_contextManager = m_defaultContextManager;
    // findCustomManager() builds the test's custom Vulkan instance, and can throw when the
    // requested instance capabilities cannot be satisfied. Queue the test before rethrowing so
    // that it still reports a result rather than disappearing from the run.
    try
    {
        m_contextManager = m_defaultContextManager->findCustomManager(vktCase, m_defaultContextManager,
                                                                      m_defaultInstCaps.operator->());
        // ContextManager acts as a Vulkan instance with a physical device.
        // The currently running test can use the information contained in
        // it for the time when the logical device has not been created.
        m_contextManager->setContextManager(m_contextManager, vktCase);
    }
    catch (...)
    {
        queueForSubprocess();
        throw;
    }

    const uint32_t usedVulkanVersion            = getUsedApiVersion(m_defaultContextManager);
    const vk::SpirvVersion baselineSpirvVersion = vk::getBaselineSpirvVersion(usedVulkanVersion);
    vk::ShaderBuildOptions defaultGlslBuildOptions(usedVulkanVersion, baselineSpirvVersion, 0u);
    vk::ShaderBuildOptions defaultHlslBuildOptions(usedVulkanVersion, baselineSpirvVersion, 0u);
    vk::SpirVAsmBuildOptions defaultSpirvAsmBuildOptions(usedVulkanVersion, baselineSpirvVersion);
    vk::SourceCollections sourceProgs(usedVulkanVersion, defaultGlslBuildOptions, defaultHlslBuildOptions,
                                      defaultSpirvAsmBuildOptions);
    const tcu::CommandLine &commandLine = m_defaultContextManager->getCommandLine();
    const bool doShaderLog              = commandLine.isLogDecompiledSpirvEnabled() && log.isShaderLoggingEnabled();

    bool needsRebuildPrograms = false;

    auto onBeforeRunTestCase = [&](de::SharedPtr<Context> outTestContext, bool callCheckSupport) -> void
    {
        queueForSubprocess();

        m_resourceInterface->initTestCase(casePath);
        // non-const delayedInit() is called before const checkSupport() so that changes
        // to the vktCase object made in delayedInit() are visible to other test methods.
        vktCase->delayedInit();
        if (callCheckSupport)
        {
            vktCase->checkSupport(*outTestContext);
        }
        if (vktCase->needsRebuildPrograms(vktCase, *outTestContext))
        {
            m_progCollection.clear();
            vktCase->initPrograms(sourceProgs);
            needsRebuildPrograms = true;
        }
    };

    m_context = {/* release reference counter value before serching for new context */};
    // findContext() resolves the device capabilities the test asked for and may fail - for example
    // with NotSupportedError when a requested feature cannot be satisfied. In that case
    // onBeforeRunTestCase() is never reached, so the test would never be queued and would produce no
    // result. Queue it before rethrowing so it still records an outcome.
    try
    {
        m_context = m_contextManager->findContext(m_contextManager, vktCase, m_context, m_defaultContextManager,
                                                  m_progCollection, onBeforeRunTestCase);
    }
    catch (...)
    {
        queueForSubprocess();
        throw;
    }

    for (vk::GlslSourceCollection::Iterator progIter = sourceProgs.glslSources.begin();
         progIter != sourceProgs.glslSources.end() && needsRebuildPrograms; ++progIter)
    {
        if (!spirvVersionSupported(progIter.getProgram().buildOptions.targetVersion))
            TCU_THROW(NotSupportedError, "Shader requires SPIR-V higher than available");

        const vk::ProgramBinary *const binProg =
            m_resourceInterface->buildProgram<glu::ShaderProgramInfo, vk::GlslSourceCollection::Iterator>(
                casePath, progIter, m_prebuiltBinRegistry, &m_progCollection);

        if (doShaderLog)
        {
            try
            {
                std::ostringstream disasm;

                vk::disassembleProgram(*binProg, &disasm);

                log << vk::SpirVAsmSource(disasm.str());
            }
            catch (const tcu::NotSupportedError &err)
            {
                log << err;
            }
        }
    }

    for (vk::HlslSourceCollection::Iterator progIter = sourceProgs.hlslSources.begin();
         progIter != sourceProgs.hlslSources.end() && needsRebuildPrograms; ++progIter)
    {
        if (!spirvVersionSupported(progIter.getProgram().buildOptions.targetVersion))
            TCU_THROW(NotSupportedError, "Shader requires SPIR-V higher than available");

        const vk::ProgramBinary *const binProg =
            m_resourceInterface->buildProgram<glu::ShaderProgramInfo, vk::HlslSourceCollection::Iterator>(
                casePath, progIter, m_prebuiltBinRegistry, &m_progCollection);

        if (doShaderLog)
        {
            try
            {
                std::ostringstream disasm;

                vk::disassembleProgram(*binProg, &disasm);

                log << vk::SpirVAsmSource(disasm.str());
            }
            catch (const tcu::NotSupportedError &err)
            {
                log << err;
            }
        }
    }

    for (vk::SpirVAsmCollection::Iterator asmIterator = sourceProgs.spirvAsmSources.begin();
         asmIterator != sourceProgs.spirvAsmSources.end() && needsRebuildPrograms; ++asmIterator)
    {
        if (!spirvVersionSupported(asmIterator.getProgram().buildOptions.targetVersion))
            TCU_THROW(NotSupportedError, "Shader requires SPIR-V higher than available");

        m_resourceInterface->buildProgram<vk::SpirVProgramInfo, vk::SpirVAsmCollection::Iterator>(
            casePath, asmIterator, m_prebuiltBinRegistry, &m_progCollection);
    }

    if (m_renderDoc)
        m_renderDoc->startFrame(m_contextManager->getInstanceHandle());

    DE_ASSERT(nullptr == m_testInstance);

    m_testInstance = vktCase->createInstance(*m_context);

    m_context->resultSetOnValidation(false);
}

void TestCaseExecutor::deinit(tcu::TestCase *testCase)
{
    delete m_testInstance;
    m_testInstance = nullptr;

    auto currentContext = getCurrentContext(testCase);

    if (m_contextManager && m_renderDoc)
        m_renderDoc->endFrame(m_contextManager->getInstanceHandle());

        // Collect and report any debug messages
#ifndef CTS_USES_VULKANSC
    if (currentContext->hasDebugReportRecorders())
    {
        const auto recorders = currentContext->getDebugReportRecorders();
        for (const auto &r : recorders)
        {
            if (r != nullptr)
                collectAndReportDebugMessages(*r, *currentContext);
        }
    }
#endif // CTS_USES_VULKANSC

    if (testCase != nullptr)
        logUnusedShaders(testCase);

#ifdef CTS_USES_VULKANSC
    tcu::TestContext &testContext = testCase->getTestContext();
    tcu::TestLog &log             = testContext.getLog();

    if (!testContext.getCommandLine().isSubProcess())
    {
        int currentSubprocessCount = getCurrentSubprocessCount(m_resourceInterface->getCasePath(),
                                                               testContext.getCommandLine().getSubprocessTestCount());
        if (m_testsForSubprocess.size() >= std::size_t(currentSubprocessCount))
        {
            // The device and all of its child objects are recreated below,
            // so shared data should also be recreated
            tcu::resetSharedResources(testCase);

            runTestsInSubprocess(testContext);

            // Clean up data after performing tests in subprocess and prepare system for another batch of tests
            m_testsForSubprocess.clear();
            const vk::DeviceInterface &vkd = getDefaultContext()->getDeviceInterface();
            const vk::DeviceDriverSC *dds  = dynamic_cast<const vk::DeviceDriverSC *>(&vkd);
            if (dds == nullptr)
                TCU_THROW(InternalError, "Undefined device driver for Vulkan SC");
            dds->reset();
            m_resourceInterface->resetObjects();

            suppressStandardOutput();
            log.supressLogging(true);
        }
    }
    else
    {
        bool faultFail = false;
        std::lock_guard<std::mutex> lock(Context::m_faultDataMutex);

        if (Context::m_faultData.size() != 0)
        {
            for (uint32_t i = 0; i < Context::m_faultData.size(); ++i)
            {
                log << TestLog::Message << "Fault recorded via fault callback: " << Context::m_faultData[i]
                    << TestLog::EndMessage;
                if (Context::m_faultData[i].faultLevel != VK_FAULT_LEVEL_WARNING)
                    faultFail = true;
            }
            Context::m_faultData.clear();
        }

        const vk::DeviceInterface &vkd = currentContext->getDeviceInterface();
        VkBool32 unrecordedFaults      = VK_FALSE;
        uint32_t faultCount            = 0;
        VkResult result =
            vkd.getFaultData(currentContext->getDevice(), VK_FAULT_QUERY_BEHAVIOR_GET_AND_CLEAR_ALL_FAULTS,
                             &unrecordedFaults, &faultCount, nullptr);
        if (result != VK_SUCCESS)
        {
            log << TestLog::Message << "vkGetFaultData returned error: " << getResultName(result)
                << TestLog::EndMessage;
            faultFail = true;
        }
        if (faultCount != 0)
        {
            std::vector<VkFaultData> faultData(faultCount);
            for (uint32_t i = 0; i < faultCount; ++i)
            {
                faultData[i]       = {};
                faultData[i].sType = VK_STRUCTURE_TYPE_FAULT_DATA;
            }
            result = vkd.getFaultData(currentContext->getDevice(), VK_FAULT_QUERY_BEHAVIOR_GET_AND_CLEAR_ALL_FAULTS,
                                      &unrecordedFaults, &faultCount, faultData.data());
            if (result != VK_SUCCESS)
            {
                log << TestLog::Message << "vkGetFaultData returned error: " << getResultName(result)
                    << TestLog::EndMessage;
                faultFail = true;
            }
            for (uint32_t i = 0; i < faultCount; ++i)
            {
                log << TestLog::Message << "Fault recorded via vkGetFaultData: " << faultData[i] << TestLog::EndMessage;
                if (faultData[i].faultLevel != VK_FAULT_LEVEL_WARNING)
                    faultFail = true;
            }
        }
        if (faultFail)
            testContext.setTestResult(QP_TEST_RESULT_FAIL, "Fault occurred");
    }
#endif // CTS_USES_VULKANSC

    currentContext = {/* conscious release of the references counter */};
    m_context      = {/* conscious release of the references counter */};
    m_defaultContextManager->removeDevicesThatShouldBeRemovedOnTestExit(m_contextManager);
    // Intentionally reset m_context to allow devices cleanup.
    // At this point the old Context may be destroyed.
    // Next iteration will recreate a fresh Context.

    m_contextManager = {/* conscious release of the references counter */};
    m_defaultContextManager->removeInstancesThatShouldBeRemovedOnTestExit(m_contextManager.operator->());
    // Intentionally reset m_contextManager to allow instances cleanup.
    // At this point the old ContextManager may be destroyed.
    // Next iteration will recreate a fresh ContextManager.
}

void TestCaseExecutor::logUnusedShaders(tcu::TestCase *testCase)
{
    const qpTestResult testResult = testCase->getTestContext().getTestResult();

    if (testResult == QP_TEST_RESULT_PASS || testResult == QP_TEST_RESULT_QUALITY_WARNING ||
        testResult == QP_TEST_RESULT_COMPATIBILITY_WARNING)
    {
        bool unusedShaders = false;

        for (vk::BinaryCollection::Iterator it = m_progCollection.begin(); it != m_progCollection.end(); ++it)
        {
            if (!it.getProgram().getUsed())
            {
                unusedShaders = true;

                break;
            }
        }

        if (unusedShaders)
        {
            std::string message;

            for (vk::BinaryCollection::Iterator it = m_progCollection.begin(); it != m_progCollection.end(); ++it)
            {
                if (!it.getProgram().getUsed())
                    message += it.getName() + ",";
            }

            message.resize(message.size() - 1);

            message = std::string("Unused shaders: ") + message;

            testCase->getTestContext().getLog() << TestLog::Message << message << TestLog::EndMessage;
        }
    }
}

tcu::TestNode::IterateResult TestCaseExecutor::iterate(tcu::TestCase *testCase)
{
    DE_ASSERT(m_testInstance);

    const tcu::TestStatus result = m_testInstance->iterate();

    if (result.isComplete())
    {
        auto currentContext = getCurrentContext(testCase);

        // Vulkan tests shouldn't set result directly except when using a debug report messenger to catch validation errors.
        DE_ASSERT(currentContext->getTestContext().getTestResult() == QP_TEST_RESULT_LAST ||
                  currentContext->resultSetOnValidation());

        // Override result if not set previously by a debug report messenger.
        if (!currentContext->resultSetOnValidation())
            currentContext->getTestContext().setTestResult(result.getCode(), result.getDescription().c_str());
        return tcu::TestNode::STOP;
    }
    else
        return tcu::TestNode::CONTINUE;
}

void TestCaseExecutor::deinitTestPackage(tcu::TestContext &testCtx)
{
#ifdef CTS_USES_VULKANSC
    if (!testCtx.getCommandLine().isSubProcess())
    {
        if (!m_testsForSubprocess.empty())
        {
            runTestsInSubprocess(testCtx);

            // Clean up data after performing tests in subprocess and prepare system for another batch of tests
            m_testsForSubprocess.clear();

            const vk::DeviceInterface &vkd = getDefaultContext()->getDeviceInterface();
            const vk::DeviceDriverSC *dds  = dynamic_cast<const vk::DeviceDriverSC *>(&vkd);
            if (dds == nullptr)
                TCU_THROW(InternalError, "Undefined device driver for Vulkan SC");
            dds->reset();

            m_resourceInterface->resetObjects();
        }

        // Tests are finished. Next tests ( if any ) will come from other test package and test executor
        if (!testCtx.getCommandLine().quietMode())
            restoreStandardOutput();
        testCtx.getLog().supressLogging(false);
    }
    m_resourceInterface->resetPipelineCaches();
#else
    DE_UNREF(testCtx);
#endif // CTS_USES_VULKANSC

    // The last case of the package has run: free the compiler's process-wide data
    vk::finalizeGlslang();
}

de::SharedPtr<Context> TestCaseExecutor::getDefaultContext() const
{
    return m_defaultContextManager->getContextForDevice(DevCaps::DefDevId);
}

de::SharedPtr<Context> TestCaseExecutor::getCurrentContext(tcu::TestCase *testCase) const
{
    TestCase *vktCase = dynamic_cast<TestCase *>(testCase);
    DE_ASSERT(vktCase);
    const auto defaultContext = getDefaultContext();
    if (m_contextManager)
    {
        const auto currentContext = m_contextManager->getContextForDevice(vktCase->getRequiredCapabilitiesId());
        if (currentContext)
            return currentContext;
    }
    return defaultContext;
}

bool TestCaseExecutor::usesLocalStatus(tcu::TestContext &testContext)
{
#ifdef CTS_USES_VULKANSC
    return !testContext.getCommandLine().isSubProcess();
#else
    DE_UNREF(testContext);
    return false;
#endif
}

void TestCaseExecutor::updateGlobalStatus(tcu::TestRunStatus &status)
{
    status.numExecuted += m_status.numExecuted;
    status.numPassed += m_status.numPassed;
    status.numNotSupported += m_status.numNotSupported;
    status.numWarnings += m_status.numWarnings;
    status.numWaived += m_status.numWaived;
    status.numFailed += m_status.numFailed;
    m_status.clear();
}

void TestCaseExecutor::reportDurations(tcu::TestContext &testCtx, const std::string &packageName,
                                       const int64_t &duration,
                                       const std::map<std::string, uint64_t> &groupsDurationTime)
{
#ifdef CTS_USES_VULKANSC
    // Send it to server to append to its log
    vksc_server::AppendRequest request;
    request.fileName = testCtx.getCommandLine().getLogFileName();

    std::ostringstream str;

    str << std::endl;
    str << "#beginTestsCasesTime" << std::endl;

    str << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>" << std::endl;
    str << "<TestsCasesTime>" << std::endl;

    str << " <Number Name=\"" << packageName
        << "\" Description=\"Total tests case duration in microseconds\" Tag=\"Time\" Unit=\"us\">" << duration
        << "</Number>" << std::endl;
    for (std::map<std::string, uint64_t>::const_iterator it = groupsDurationTime.begin();
         it != groupsDurationTime.end(); ++it)
        str << " <Number Name=\"" << it->first
            << "\" Description=\"The test group case duration in microseconds\" Tag=\"Time\" Unit=\"us\">" << it->second
            << "</Number>" << std::endl;
    str << "</TestsCasesTime>" << std::endl;
    str << std::endl;
    str << "#endTestsCasesTime" << std::endl;
    str << std::endl;
    str << "#endSession" << std::endl;

    std::string output = str.str();
    request.data.assign(output.begin(), output.end());
    vksc_server::StandardOutputServerSingleton()->SendRequest(request);
#else
    DE_UNREF(testCtx);
    DE_UNREF(packageName);
    DE_UNREF(duration);
    DE_UNREF(groupsDurationTime);
#endif // CTS_USES_VULKANSC
}

int TestCaseExecutor::getCurrentSubprocessCount(const std::string &casePath, int defaultSubprocessCount)
{
#ifdef CTS_USES_VULKANSC
    for (const auto &detailed : m_detailedSubprocessTestCount)
        if (tcu::matchWildcards(detailed.testPattern.begin(), detailed.testPattern.end(), casePath.begin(),
                                casePath.end(), false))
            return detailed.testCount;
#else
    DE_UNREF(casePath);
#endif // CTS_USES_VULKANSC
    return defaultSubprocessCount;
}

void TestCaseExecutor::runTestsInSubprocess(tcu::TestContext &testCtx)
{
#ifdef CTS_USES_VULKANSC
    if (testCtx.getCommandLine().isSubProcess())
        TCU_THROW(InternalError, "Cannot run subprocess inside subprocess : ");

    if (m_testsForSubprocess.empty())
        return;

    std::vector<int> caseFraction = testCtx.getCommandLine().getCaseFraction();

    // The parent's IPC port is unique per running process. Use it to disambiguate the
    // working-directory scratch files (sub QPA, pipeline cache, compiler log, subprocess case list)
    // so that multiple deqp-vksc instances sharing a working directory never clobber each other's
    // files. (The pipeline compiler input files live in --deqp-pipeline-dir, which is already
    // per-instance, so the prefix does not need it. jsonFileName is an in-memory IPC key scoped to
    // this parent's listener, so it does not need it either.)
    const std::string portSuffix = "_" + std::to_string(m_parentIPC->getPort());
    std::ostringstream jsonFileName, qpaFileName, pipelineCompilerOutFileName, pipelineCompilerLogFileName,
        pipelineCompilerPrefix;
    if (caseFraction.empty())
    {
        jsonFileName << "pipeline_data.txt";
        qpaFileName << "sub" << portSuffix << ".qpa";
        if (!std::string(testCtx.getCommandLine().getPipelineCompilerPath()).empty())
        {
            pipelineCompilerOutFileName << "pipeline_cache" << portSuffix << ".bin";
            pipelineCompilerLogFileName << "compiler" << portSuffix << ".log";
            pipelineCompilerPrefix << "";
        }
    }
    else
    {
        jsonFileName << "pipeline_data_" << caseFraction[0] << ".txt";
        qpaFileName << "sub_" << caseFraction[0] << portSuffix << ".qpa";
        if (!std::string(testCtx.getCommandLine().getPipelineCompilerPath()).empty())
        {
            pipelineCompilerOutFileName << "pipeline_cache_" << caseFraction[0] << portSuffix << ".bin";
            pipelineCompilerLogFileName << "compiler_" << caseFraction[0] << portSuffix << ".log";
            pipelineCompilerPrefix << "sub_" << caseFraction[0] << "_";
        }
    }

    // export data collected during statistics gathering to JSON file ( VkDeviceObjectReservationCreateInfo, SPIR-V shaders, pipelines )
    {
        m_resourceInterface->finalizeCommandBuffers();
        std::vector<uint8_t> data = m_resourceInterface->exportData();
        m_parentIPC->SetFile(jsonFileName.str(), data);
    }

    // collect current application name, add it to new commandline with subprocess parameters
    std::string newCmdLine;
    {
        std::string appName = testCtx.getCommandLine().getApplicationName();
        if (appName.empty())
            TCU_THROW(InternalError, "Application name is not defined");
        // add --deqp-subprocess option to inform deqp-vksc process that it works as slave process
        newCmdLine = appName + " --deqp-subprocess=enable --deqp-log-filename=" + qpaFileName.str();

        // add offline pipeline compiler parameters if present
        if (!std::string(testCtx.getCommandLine().getPipelineCompilerPath()).empty())
        {
            newCmdLine +=
                " --deqp-pipeline-compiler=" + std::string(testCtx.getCommandLine().getPipelineCompilerPath());
            newCmdLine += " --deqp-pipeline-file=" + pipelineCompilerOutFileName.str();
            if (!std::string(testCtx.getCommandLine().getPipelineCompilerDataDir()).empty())
                newCmdLine +=
                    " --deqp-pipeline-dir=" + std::string(testCtx.getCommandLine().getPipelineCompilerDataDir());
            newCmdLine += " --deqp-pipeline-logfile=" + pipelineCompilerLogFileName.str();
            if (!pipelineCompilerPrefix.str().empty())
                newCmdLine += " --deqp-pipeline-prefix=" + pipelineCompilerPrefix.str();
            if (!std::string(testCtx.getCommandLine().getPipelineCompilerArgs()).empty())
                newCmdLine +=
                    " --deqp-pipeline-args=\"" + std::string(testCtx.getCommandLine().getPipelineCompilerArgs()) + "\"";
        }

        // Tell the subprocess which port to use for IPC. The parent picked a free ephemeral port
        // at construction, so each concurrent deqp-vksc instance uses a distinct port.
        newCmdLine += " --deqp-ipc-port=" + std::to_string(m_parentIPC->getPort());
    }

    // collect parameters, remove parameters associated with case filter and case fraction. We will provide our own case list
    {
        std::string originalCmdLine = testCtx.getCommandLine().getInitialCmdLine();

        // brave ( but working ) assumption that each CTS parameter starts with "--deqp"

        const std::string paramStr("--deqp");
        std::vector<std::string> skipElements = {"--deqp-case",
                                                 "--deqp-stdin-caselist",
                                                 "--deqp-log-filename",
                                                 "--deqp-pipeline-compiler",
                                                 "--deqp-pipeline-dir",
                                                 "--deqp-pipeline-args",
                                                 "--deqp-pipeline-file",
                                                 "--deqp-pipeline-logfile",
                                                 "--deqp-pipeline-prefix",
                                                 "--deqp-ipc-port"};
        const std::string replaceElements[]{"-n ", "-n\t", "-f ", "-f\t"};

        std::size_t pos = 0;

        while (pos != std::string::npos)
        {
            for (const std::string &replaceElement : replaceElements)
            {
                if (std::size_t repl = originalCmdLine.find(replaceElement, pos); repl != std::string::npos)
                {
                    originalCmdLine.replace(repl, replaceElement.length(), skipElements.at(0));
                    pos = repl;
                    break;
                }
                else
                {
                    pos = std::string::npos;
                }
            }
        }

        pos = 0;
        std::vector<std::size_t> argPos;
        while ((pos = originalCmdLine.find(paramStr, pos)) != std::string::npos)
            argPos.push_back(pos++);
        if (!argPos.empty())
            argPos.push_back(originalCmdLine.size());

        std::vector<std::string> args;
        for (std::size_t i = 0; i < argPos.size() - 1; ++i)
        {
            std::string s     = originalCmdLine.substr(argPos[i], argPos[i + 1] - argPos[i]);
            std::size_t found = s.find_last_not_of(' ');
            if (found != std::string::npos)
            {
                s.erase(found + 1);
                args.push_back(s);
            }
        }
        for (std::size_t i = 0; i < args.size(); ++i)
        {
            bool skipElement = false;
            for (const auto &elem : skipElements)
                if (args[i].find(elem) == 0)
                {
                    skipElement = true;
                    break;
                }
            if (skipElement)
                continue;
            newCmdLine = newCmdLine + " " + args[i];
        }
    }

    // create --deqp-case list from tests collected in m_testsForSubprocess
    std::string subprocessTestList;
    for (auto it = begin(m_testsForSubprocess); it != end(m_testsForSubprocess); ++it)
    {
        auto nit = it;
        ++nit;

        subprocessTestList += *it;
        if (nit != end(m_testsForSubprocess))
            subprocessTestList += "\n";
    }

    std::string caseListName =
        "subcaselist" + (caseFraction.empty() ? std::string("") : de::toString(caseFraction[0])) + portSuffix + ".txt";

    deFile *exportFile = deFile_create(caseListName.c_str(), DE_FILEMODE_CREATE | DE_FILEMODE_OPEN | DE_FILEMODE_WRITE |
                                                                 DE_FILEMODE_TRUNCATE);
    int64_t numWritten = 0;
    deFile_write(exportFile, subprocessTestList.c_str(), subprocessTestList.size(), &numWritten);
    deFile_destroy(exportFile);
    newCmdLine = newCmdLine + " --deqp-caselist-file=" + caseListName;

    // restore cout and cerr
    if (!testCtx.getCommandLine().quietMode())
        restoreStandardOutput();

    // create subprocess which will perform real tests
    std::string subProcessExitCodeInfo;
    {
        deProcess *process = deProcess_create();

        if (deProcess_start(process, newCmdLine.c_str(), ".") != true)
        {
            std::string err = deProcess_getLastError(process);
            deProcess_destroy(process);
            process = nullptr;
            TCU_THROW(InternalError, "Error while running subprocess : " + err);
        }
        std::string whole;
        whole.reserve(1024 * 4);

        // create a separate thread that captures std::err output
        de::MovePtr<std::thread> errThread(new std::thread(
            [&process]
            {
                deFile *subErr      = deProcess_getStdErr(process);
                char errBuffer[128] = {0};
                int64_t errNumRead  = 0;
                while (deFile_read(subErr, errBuffer, sizeof(errBuffer) - 1, &errNumRead) == DE_FILERESULT_SUCCESS)
                {
                    errBuffer[errNumRead] = 0;
                }
            }));

        deFile *subOutput   = deProcess_getStdOut(process);
        char outBuffer[128] = {0};
        int64_t numRead     = 0;
        while (deFile_read(subOutput, outBuffer, sizeof(outBuffer) - 1, &numRead) == DE_FILERESULT_SUCCESS)
        {
            outBuffer[numRead] = 0;
            qpPrint(outBuffer);
            whole += outBuffer;
        }
        errThread->join();
        if (deProcess_waitForFinish(process))
        {
            const int exitCode = deProcess_getExitCode(process);
            std::stringstream s;

            s << " Subprocess failed with exit code " << exitCode << "(" << std::hex << exitCode << ")";

            subProcessExitCodeInfo = s.str();
        }
        deProcess_destroy(process);

        vksc_server::RemoteWrite(0, whole.c_str());
    }

    // copy test information from sub.qpa to main log
    {
        std::ifstream subQpa(qpaFileName.str(), std::ios::binary);
        std::string subQpaText{std::istreambuf_iterator<char>(subQpa), std::istreambuf_iterator<char>()};
        {
            std::string beginText("#beginTestCaseResult");
            std::string endText("#endTestCaseResult");
            std::size_t beginPos = subQpaText.find(beginText);
            std::size_t endPos   = subQpaText.rfind(endText);
            if (beginPos == std::string::npos || endPos == std::string::npos)
                TCU_THROW(InternalError, "Couldn't match tags from " + qpaFileName.str() + subProcessExitCodeInfo);

            std::string subQpaCopy =
                "\n" + std::string(subQpaText.begin() + beginPos, subQpaText.begin() + endPos + endText.size()) + "\n";

            if (!std::string(testCtx.getCommandLine().getServerAddress()).empty())
            {
                // Send it to server to append to its log
                vksc_server::AppendRequest request;
                request.fileName = testCtx.getCommandLine().getLogFileName();
                request.data.assign(subQpaCopy.begin(), subQpaCopy.end());
                vksc_server::StandardOutputServerSingleton()->SendRequest(request);
            }
            else
            {
                // Write it to parent's log
                try
                {
                    testCtx.getLog().supressLogging(false);
                    testCtx.getLog().writeRaw(subQpaCopy.c_str());
                }
                catch (...)
                {
                    testCtx.getLog().supressLogging(true);
                    throw;
                }
                testCtx.getLog().supressLogging(true);
            }
        }

        {
            std::string beginStat("#SubProcessStatus");
            std::size_t beginPos = subQpaText.find(beginStat);
            if (beginPos == std::string::npos)
                TCU_THROW(InternalError,
                          "Couldn't match #SubProcessStatus tag from " + qpaFileName.str() + subProcessExitCodeInfo);

            std::string subQpaStat(subQpaText.begin() + beginPos + beginStat.size(), subQpaText.end());

            std::istringstream str(subQpaStat);
            int numExecuted, numPassed, numFailed, numNotSupported, numWarnings, numWaived;
            str >> numExecuted >> numPassed >> numFailed >> numNotSupported >> numWarnings >> numWaived;

            m_status.numExecuted += numExecuted;
            m_status.numPassed += numPassed;
            m_status.numNotSupported += numNotSupported;
            m_status.numWarnings += numWarnings;
            m_status.numWaived += numWaived;
            m_status.numFailed += numFailed;
        }

        deDeleteFile(qpaFileName.str().c_str());
    }
#else
    DE_UNREF(testCtx);
#endif // CTS_USES_VULKANSC
}

bool TestCaseExecutor::spirvVersionSupported(vk::SpirvVersion spirvVersion)
{
    auto defaultContext = getDefaultContext();

    if (spirvVersion <= vk::getMaxSpirvVersionForVulkan(defaultContext->getUsedApiVersion()))
        return true;

    if (spirvVersion <= vk::SPIRV_VERSION_1_4)
        return defaultContext->isDeviceFunctionalitySupported("VK_KHR_spirv_1_4");

    return false;
}

// GLSL shader tests

void createGlslTests(tcu::TestCaseGroup *glslTests)
{
    tcu::TestContext &testCtx = glslTests->getTestContext();

    // ShaderLibrary-based tests
    static const struct
    {
        const char *name;
    } s_es310Tests[] = {
        {"arrays"},    {"conditionals"}, {"constant_expressions"},
        {"constants"}, {"conversions"},  {"functions"},
        {"linkage"},   {"scoping"},      {"swizzles"},
    };

    for (int ndx = 0; ndx < DE_LENGTH_OF_ARRAY(s_es310Tests); ndx++)
        glslTests->addChild(
            createShaderLibraryGroup(testCtx, s_es310Tests[ndx].name,
                                     std::string("vulkan/glsl/es310/") + s_es310Tests[ndx].name + ".test")
                .release());

    static const struct
    {
        const char *name;
    } s_440Tests[] = {
        {"linkage"},
    };

    de::MovePtr<tcu::TestCaseGroup> glsl440Tests =
        de::MovePtr<tcu::TestCaseGroup>(new tcu::TestCaseGroup(testCtx, "440"));

    for (int ndx = 0; ndx < DE_LENGTH_OF_ARRAY(s_440Tests); ndx++)
        glsl440Tests->addChild(
            createShaderLibraryGroup(testCtx, s_440Tests[ndx].name,
                                     std::string("vulkan/glsl/440/") + s_440Tests[ndx].name + ".test")
                .release());

    glslTests->addChild(glsl440Tests.release());

    // ShaderRenderCase-based tests
    glslTests->addChild(sr::createDerivateTests(testCtx));
    glslTests->addChild(sr::createDiscardTests(testCtx));
    glslTests->addChild(sr::createHelperInvocationTests(testCtx));
#ifndef CTS_USES_VULKANSC
    glslTests->addChild(sr::createDemoteTests(testCtx));
    glslTests->addChild(shaderexecutor::createBFloat16Tests(testCtx));
#endif // CTS_USES_VULKANSC
    glslTests->addChild(sr::createIndexingTests(testCtx));
    glslTests->addChild(sr::createShaderInvarianceTests(testCtx));
    glslTests->addChild(sr::createLimitTests(testCtx));
    glslTests->addChild(sr::createLoopTests(testCtx));
    glslTests->addChild(sr::createMatrixTests(testCtx));
    glslTests->addChild(sr::createOperatorTests(testCtx));
    glslTests->addChild(sr::createShaderPreciseTests(testCtx));
    glslTests->addChild(sr::createReturnTests(testCtx));
    glslTests->addChild(sr::createStructTests(testCtx));
    glslTests->addChild(sr::createSwitchTests(testCtx));
    glslTests->addChild(sr::createTextureFunctionTests(testCtx));
    glslTests->addChild(sr::createTextureGatherTests(testCtx));
    glslTests->addChild(sr::createBuiltinVarTests(testCtx));

    // ShaderExecutor-based tests
    glslTests->addChild(shaderexecutor::createBuiltinTests(testCtx));
    glslTests->addChild(shaderexecutor::createOpaqueTypeIndexingTests(testCtx));
    glslTests->addChild(shaderexecutor::createAtomicOperationTests(testCtx));
    glslTests->addChild(shaderexecutor::createShaderClockTests(testCtx));
    glslTests->addChild(shaderexecutor::createShaderHelperInvocationsTests(testCtx));

#ifndef CTS_USES_VULKANSC
    // Amber GLSL tests.
    glslTests->addChild(cts_amber::createCombinedOperationsGroup(testCtx));
    glslTests->addChild(cts_amber::createCrashTestGroup(testCtx));
    glslTests->addChild(cts_amber::createLogicalCopyGroup(testCtx));
    glslTests->addChild(shaderexecutor::createShaderExpectAssumeTests(testCtx));
#endif // CTS_USES_VULKANSC
}

// TestPackage

BaseTestPackage::BaseTestPackage(tcu::TestContext &testCtx, const char *name) : tcu::TestPackage(testCtx, name, "")
{
}

BaseTestPackage::~BaseTestPackage(void)
{
}

#ifdef CTS_USES_VULKAN

TestPackage::TestPackage(tcu::TestContext &testCtx) : BaseTestPackage(testCtx, "dEQP-VK")
{
}

TestPackage::~TestPackage(void)
{
}

AmberTestPackage::AmberTestPackage(tcu::TestContext &testCtx) : BaseTestPackage(testCtx, "dEQP-VK-amber")
{
}

AmberTestPackage::~AmberTestPackage(void)
{
}

ExperimentalTestPackage::ExperimentalTestPackage(tcu::TestContext &testCtx)
    : BaseTestPackage(testCtx, "dEQP-VK-experimental")
{
}

ExperimentalTestPackage::~ExperimentalTestPackage(void)
{
}

#endif

#ifdef CTS_USES_VULKANSC

TestPackageSC::TestPackageSC(tcu::TestContext &testCtx) : BaseTestPackage(testCtx, "dEQP-VKSC")
{
}

TestPackageSC::~TestPackageSC(void)
{
}

#endif // CTS_USES_VULKANSC

tcu::TestCaseExecutor *BaseTestPackage::createExecutor(void) const
{
    return new TestCaseExecutor(m_testCtx);
}

tcu::TestCaseGroup *createGlslTests(tcu::TestContext &testCtx, const std::string &name)
{
    return createTestGroup(testCtx, name, createGlslTests);
}

#ifdef CTS_USES_VULKAN

void TestPackage::init(void)
{
    addRootChild("info", m_caseListFilter, info::createTests);
    addRootChild("api", m_caseListFilter, api::createTests);
    addRootChild("memory", m_caseListFilter, memory::createTests);
    addRootChild("pipeline", m_caseListFilter, pipeline::createTests);
    addRootChild("binding_model", m_caseListFilter, BindingModel::createTests);
    addRootChild("spirv_assembly", m_caseListFilter, SpirVAssembly::createTests);
    addRootChild("glsl", m_caseListFilter, createGlslTests);
    addRootChild("renderpasses", m_caseListFilter, createRenderPassesTests);
    addRootChild("ubo", m_caseListFilter, ubo::createTests);
    addRootChild("dynamic_state", m_caseListFilter, DynamicState::createTests);
    addRootChild("ssbo", m_caseListFilter, ssbo::createTests);
    addRootChild("query_pool", m_caseListFilter, QueryPool::createTests);
    addRootChild("draw", m_caseListFilter, Draw::createTests);
    addRootChild("compute", m_caseListFilter, compute::createTests);
    addRootChild("image", m_caseListFilter, image::createTests);
    addRootChild("image_processing", m_caseListFilter, ImageProcessing::createTests);
    addRootChild("wsi", m_caseListFilter, wsi::createTests);
    addRootChild("synchronization", m_caseListFilter, createSynchronizationTests);
    addRootChild("synchronization2", m_caseListFilter, createSynchronization2Tests);
    addRootChild("sparse_resources", m_caseListFilter, sparse::createTests);
    addRootChild("tessellation", m_caseListFilter, tessellation::createTests);
    addRootChild("rasterization", m_caseListFilter, rasterization::createTests);
    addRootChild("clipping", m_caseListFilter, clipping::createTests);
    addRootChild("fragment_operations", m_caseListFilter, FragmentOperations::createTests);
    addRootChild("texture", m_caseListFilter, texture::createTests);
    addRootChild("geometry", m_caseListFilter, geometry::createTests);
    addRootChild("robustness", m_caseListFilter, robustness::createTests);
    addRootChild("multiview", m_caseListFilter, MultiView::createTests);
    addRootChild("subgroups", m_caseListFilter, subgroups::createTests);
    addRootChild("ycbcr", m_caseListFilter, ycbcr::createTests);
    addRootChild("protected_memory", m_caseListFilter, ProtectedMem::createTests);
    addRootChild("device_group", m_caseListFilter, DeviceGroup::createTests);
    addRootChild("memory_model", m_caseListFilter, MemoryModel::createTests);
    addRootChild("conditional_rendering", m_caseListFilter, conditional::createTests);
    addRootChild("graphicsfuzz", m_caseListFilter, cts_amber::createGraphicsFuzzTests);
    addRootChild("imageless_framebuffer", m_caseListFilter, imageless::createTests);
    addRootChild("transform_feedback", m_caseListFilter, TransformFeedback::createTests);
    addRootChild("descriptor_indexing", m_caseListFilter, DescriptorIndexing::createTests);
    addRootChild("fragment_shader_interlock", m_caseListFilter, FragmentShaderInterlock::createTests);
    addRootChild("drm_format_modifiers", m_caseListFilter, modifiers::createTests);
    addRootChild("ray_tracing_pipeline", m_caseListFilter, RayTracing::createTests);
    addRootChild("ray_query", m_caseListFilter, RayQuery::createTests);
    addRootChild("fragment_shading_rate", m_caseListFilter, FragmentShadingRate::createTests);
    addRootChild("reconvergence", m_caseListFilter, Reconvergence::createTests);
    addRootChild("shader_abort", m_caseListFilter, postmortem::createShaderAbortTests);
    addRootChild("mesh_shader", m_caseListFilter, MeshShader::createTests);
    addRootChild("fragment_shading_barycentric", m_caseListFilter, FragmentShadingBarycentric::createTests);
    // Amber depth pipeline tests
    addRootChild("depth", m_caseListFilter, cts_amber::createAmberDepthGroup);
    addRootChild("video", m_caseListFilter, video::createTests);
    addRootChild("shader_object", m_caseListFilter, ShaderObject::createTests);
    addRootChild("dgc", m_caseListFilter, DGC::createTests);
    addRootChild("cooperative_vector", m_caseListFilter, cooperative_vector::createTests);
    addRootChild("tensor", m_caseListFilter, tensor::createTests);
    addRootChild("data_graph", m_caseListFilter, dataGraph::createTests);
    addRootChild("postmortem", m_caseListFilter, postmortem::createTests);
}

std::string pathToTestName(const std::string path)
{
    std::string testName = path;
    for (size_t id = 0; id < testName.size(); ++id)
    {
        const char c = testName[id];
        if (!(de::inRange(c, 'a', 'z') || de::inRange(c, 'A', 'Z') || de::inRange(c, '0', '9')))
        {
            testName[id] = '_';
        }
    }
    return testName;
}

void AmberTestPackage::init()
{
    if (getTestContext().getCommandLine().getAmberTestPath())
    {
        std::string amberTestPath = getTestContext().getCommandLine().getAmberTestPath();
        std::string amberTestName = pathToTestName(amberTestPath);
        cts_amber::AmberTestCase *testCase =
            new cts_amber::AmberTestCase(m_testCtx, amberTestName.c_str(), "", amberTestPath);
        addChild(testCase);
    }
    else if (getTestContext().getCommandLine().getAmberListFilePath())
    {
        std::string amberListPath = getTestContext().getCommandLine().getAmberListFilePath();

        std::ifstream file(amberListPath);

        if (file.is_open())
        {
            std::string amberTestPath;

            while (std::getline(file, amberTestPath))
            {
                if (amberTestPath.empty())
                {
                    continue;
                }

                std::string amberTestName = pathToTestName(amberTestPath);
                cts_amber::AmberTestCase *testCase =
                    new cts_amber::AmberTestCase(m_testCtx, amberTestName.c_str(), "", amberTestPath);
                addChild(testCase);
            }

            file.close();
        }
    }
}

void ExperimentalTestPackage::init(void)
{
    addRootChild("postmortem", m_caseListFilter, postmortem::createTestsExperimental);
    addRootChild("reconvergence", m_caseListFilter, Reconvergence::createTestsExperimental);
}

#endif

#ifdef CTS_USES_VULKANSC

void TestPackageSC::init(void)
{
    addRootChild("info", m_caseListFilter, info::createTests);
    addRootChild("api", m_caseListFilter, api::createTests);
    addRootChild("memory", m_caseListFilter, memory::createTests);
    addRootChild("pipeline", m_caseListFilter, pipeline::createTests);
    addRootChild("binding_model", m_caseListFilter, BindingModel::createTests);
    addRootChild("spirv_assembly", m_caseListFilter, SpirVAssembly::createTests);
    addRootChild("glsl", m_caseListFilter, createGlslTests);
    addRootChild("renderpasses", m_caseListFilter, createRenderPassesTests);
    addRootChild("ubo", m_caseListFilter, ubo::createTests);
    addRootChild("dynamic_state", m_caseListFilter, DynamicState::createTests);
    addRootChild("ssbo", m_caseListFilter, ssbo::createTests);
    addRootChild("query_pool", m_caseListFilter, QueryPool::createTests);
    addRootChild("draw", m_caseListFilter, Draw::createTests);
    addRootChild("compute", m_caseListFilter, compute::createTests);
    addRootChild("image", m_caseListFilter, image::createTests);
    // addRootChild("wsi", m_caseListFilter, wsi::createTests);
    addRootChild("synchronization", m_caseListFilter, createSynchronizationTests);
    addRootChild("synchronization2", m_caseListFilter, createSynchronization2Tests);
    // addRootChild("sparse_resources", m_caseListFilter, sparse::createTests);
    addRootChild("tessellation", m_caseListFilter, tessellation::createTests);
    addRootChild("rasterization", m_caseListFilter, rasterization::createTests);
    addRootChild("clipping", m_caseListFilter, clipping::createTests);
    addRootChild("fragment_operations", m_caseListFilter, FragmentOperations::createTests);
    addRootChild("texture", m_caseListFilter, texture::createTests);
    addRootChild("geometry", m_caseListFilter, geometry::createTests);
    addRootChild("robustness", m_caseListFilter, robustness::createTests);
    addRootChild("multiview", m_caseListFilter, MultiView::createTests);
    addRootChild("subgroups", m_caseListFilter, subgroups::createTests);
    addRootChild("ycbcr", m_caseListFilter, ycbcr::createTests);
    addRootChild("protected_memory", m_caseListFilter, ProtectedMem::createTests);
    addRootChild("device_group", m_caseListFilter, DeviceGroup::createTests);
    addRootChild("memory_model", m_caseListFilter, MemoryModel::createTests);
    // addRootChild("conditional_rendering", m_caseListFilter, conditional::createTests);
    // addRootChild("graphicsfuzz", m_caseListFilter, cts_amber::createGraphicsFuzzTests);
    addRootChild("imageless_framebuffer", m_caseListFilter, imageless::createTests);
    // addRootChild("transform_feedback", m_caseListFilter, TransformFeedback::createTests);
    addRootChild("descriptor_indexing", m_caseListFilter, DescriptorIndexing::createTests);
    addRootChild("fragment_shader_interlock", m_caseListFilter, FragmentShaderInterlock::createTests);
    // addRootChild("drm_format_modifiers", m_caseListFilter, modifiers::createTests);
    // addRootChild("ray_tracing_pipeline", m_caseListFilter, RayTracing::createTests);
    // addRootChild("ray_query", m_caseListFilter, RayQuery::createTests);
    addRootChild("fragment_shading_rate", m_caseListFilter, FragmentShadingRate::createTests);
    addChild(sc::createTests(m_testCtx));
    // addChild(cooperative_vector::createTests (m_testCtx));
}

#endif // CTS_USES_VULKANSC

} // namespace vkt
