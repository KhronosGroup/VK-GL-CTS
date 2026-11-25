#ifndef _VKTLARGEBUFFERTRANSFERUTIL_HPP
#define _VKTLARGEBUFFERTRANSFERUTIL_HPP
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
 * \brief Large (1 and 2 GiB) buffer copy and fill tests
 *//*--------------------------------------------------------------------*/

#include "tcuTestCase.hpp"

namespace vkt
{
namespace LargeBufferTransfer
{

enum class Operation
{
    COPY = 0,
    FILL,
};

enum class QueueType
{
    UNIVERSAL = 0,
    TRANSFER,
};

// Adds the large buffer copy or fill cases for the given queue type to the group, and marks the group so all its cases
// run in fraction 0 only. The cases use vkCmdCopyBuffer/vkCmdFillBuffer or, if useAddressCommands is true,
// vkCmdCopyMemoryKHR/vkCmdFillMemoryKHR. Copy case names do not depend on useAddressCommands, so copy cases with and
// without address commands must go in different groups.
void addLargeBufferTransferCases(tcu::TestCaseGroup *group, Operation operation, QueueType queueType,
                                 bool useAddressCommands);

} // namespace LargeBufferTransfer
} // namespace vkt

#endif // _VKTLARGEBUFFERTRANSFERUTIL_HPP
