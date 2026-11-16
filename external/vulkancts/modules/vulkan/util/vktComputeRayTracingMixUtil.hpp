#ifndef _VKTCOMPUTERAYTRACINGMIXUTIL_HPP
#define _VKTCOMPUTERAYTRACINGMIXUTIL_HPP
/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2026 The Khronos Group Inc.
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
 * \brief Tests mixing compute and ray tracing work in a command buffer
 *//*--------------------------------------------------------------------*/

#include "tcuTestCase.hpp"

#include <string>

namespace vkt
{
namespace ComputeRayTracingMix
{

#ifndef CTS_USES_VULKANSC

// What compute work is bound with in the generated test cases.
enum class ComputeType
{
    PIPELINE = 0,  // Compute pipelines only.
    SHADER_OBJECT, // Compute shader objects, plus a few cases mixing them with compute pipelines.
};

tcu::TestCaseGroup *createTests(tcu::TestContext &testCtx, const std::string &groupName, ComputeType computeType);

#endif // CTS_USES_VULKANSC

} // namespace ComputeRayTracingMix
} // namespace vkt

#endif // _VKTCOMPUTERAYTRACINGMIXUTIL_HPP
