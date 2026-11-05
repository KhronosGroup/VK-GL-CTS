/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2019 The Khronos Group Inc.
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
 * \brief Vulkan Imageless Framebuffer Tests
 *//*--------------------------------------------------------------------*/

#include "vktImagelessFramebufferTests.hpp"
#include "vktTestCase.hpp"

#include "deUniquePtr.hpp"
#include "deRandom.hpp"

#include "tcuImageCompare.hpp"
#include "tcuRGBA.hpp"

#include "vkCmdUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkRefUtil.hpp"
#include "vkTypeUtil.hpp"
#include "vkBuilderUtil.hpp"

#include <iostream>
#include <cstring>

namespace vkt::imageless
{

namespace
{
using namespace vk;
using de::MovePtr;
using de::SharedPtr;
using de::UniquePtr;

typedef SharedPtr<Unique<VkPipeline>> SharedPtrVkPipeline;

enum TestType
{
    TEST_TYPE_COLOR = 0,
    TEST_TYPE_DEPTH_STENCIL,
    TEST_TYPE_COLOR_RESOLVE,
    TEST_TYPE_DEPTH_STENCIL_RESOLVE,
    TEST_TYPE_MULTISUBPASS,
    TEST_TYPE_DIFFERENT_ATTACHMENTS,
    TEST_TYPE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED,
    TEST_TYPE_LAST
};

enum AspectFlagBits
{
    ASPECT_NONE          = 0,
    ASPECT_COLOR         = (1 << 0),
    ASPECT_DEPTH         = (1 << 1),
    ASPECT_STENCIL       = (1 << 2),
    ASPECT_DEPTH_STENCIL = ASPECT_DEPTH | ASPECT_STENCIL,
};
typedef uint32_t AspectFlags;

const uint32_t NO_SAMPLE  = static_cast<uint32_t>(-1);
const uint32_t NO_SUBPASS = static_cast<uint32_t>(-1);

struct TestParameters
{
    TestType testType;
    VkFormat colorFormat;
    VkFormat dsFormat;
    bool extendedFlags;
};

template <typename T>
inline SharedPtr<Unique<T>> makeSharedPtr(Move<T> move)
{
    return SharedPtr<Unique<T>>(new Unique<T>(move));
}

VkSampleCountFlagBits sampleCountBitFromSampleCount(uint32_t count)
{
    switch (count)
    {
    case 1:
        return VK_SAMPLE_COUNT_1_BIT;
    case 2:
        return VK_SAMPLE_COUNT_2_BIT;
    case 4:
        return VK_SAMPLE_COUNT_4_BIT;
    case 8:
        return VK_SAMPLE_COUNT_8_BIT;
    case 16:
        return VK_SAMPLE_COUNT_16_BIT;
    case 32:
        return VK_SAMPLE_COUNT_32_BIT;
    case 64:
        return VK_SAMPLE_COUNT_64_BIT;

    default:
        DE_FATAL("Invalid sample count");
        return (VkSampleCountFlagBits)0x0;
    }
}

VkAttachmentReference2 convertAttachmentReference(const VkAttachmentReference &attachmentReference,
                                                  const VkImageAspectFlags aspectMask)
{
    return {
        VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, //  VkStructureType sType;
        nullptr,                                  //  const void* pNext;
        attachmentReference.attachment,           //  uint32_t attachment;
        attachmentReference.layout,               //  VkImageLayout layout;
        aspectMask                                //  VkImageAspectFlags aspectMask;
    };
}

std::vector<VkAttachmentDescription2> convertAttachmentDescriptions(
    const std::vector<VkAttachmentDescription> &attachmentDescriptions)
{
    std::vector<VkAttachmentDescription2> attachmentDescriptions2;

    attachmentDescriptions2.reserve(attachmentDescriptions.size());

    for (const auto &attachmentDescription : attachmentDescriptions)
    {
        const VkAttachmentDescription2 attachmentDescription2{
            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, //  VkStructureType sType;
            nullptr,                                    //  const void* pNext;
            attachmentDescription.flags,                //  VkAttachmentDescriptionFlags flags;
            attachmentDescription.format,               //  VkFormat format;
            attachmentDescription.samples,              //  VkSampleCountFlagBits samples;
            attachmentDescription.loadOp,               //  VkAttachmentLoadOp loadOp;
            attachmentDescription.storeOp,              //  VkAttachmentStoreOp storeOp;
            attachmentDescription.stencilLoadOp,        //  VkAttachmentLoadOp stencilLoadOp;
            attachmentDescription.stencilStoreOp,       //  VkAttachmentStoreOp stencilStoreOp;
            attachmentDescription.initialLayout,        //  VkImageLayout initialLayout;
            attachmentDescription.finalLayout,          //  VkImageLayout finalLayout;
        };

        attachmentDescriptions2.push_back(attachmentDescription2);
    }

    return attachmentDescriptions2;
}

Move<VkPipeline> makeGraphicsPipeline(const DeviceInterface &vk, const VkDevice device,
                                      const VkPipelineLayout pipelineLayout, const VkRenderPass renderPass,
                                      const VkShaderModule vertexModule, const VkShaderModule fragmendModule,
                                      const VkExtent2D renderSize, const AspectFlags depthStencilAspects = ASPECT_NONE,
                                      const VkSampleCountFlagBits sampleCountBits = VK_SAMPLE_COUNT_1_BIT,
                                      const uint32_t subpass                      = 0)
{
    const bool useDepth   = (depthStencilAspects & ASPECT_DEPTH) != 0;
    const bool useStencil = (depthStencilAspects & ASPECT_STENCIL) != 0;
    const std::vector<VkViewport> viewports(1, makeViewport(renderSize));
    const std::vector<VkRect2D> scissors(1, makeRect2D(renderSize));
    const VkStencilOpState stencilOpState = {
        VK_STENCIL_OP_KEEP,                //  VkStencilOp failOp;
        VK_STENCIL_OP_INCREMENT_AND_CLAMP, //  VkStencilOp passOp;
        VK_STENCIL_OP_KEEP,                //  VkStencilOp depthFailOp;
        VK_COMPARE_OP_ALWAYS,              //  VkCompareOp compareOp;
        ~0u,                               //  uint32_t compareMask;
        ~0u,                               //  uint32_t writeMask;
        0u                                 //  uint32_t reference;
    };
    const VkPipelineDepthStencilStateCreateInfo pipelineDepthStencilStateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, //  VkStructureType sType;
        nullptr,                                                    //  const void* pNext;
        (VkPipelineDepthStencilStateCreateFlags)0,                  //  VkPipelineDepthStencilStateCreateFlags flags;
        useDepth ? VK_TRUE : VK_FALSE,                              //  VkBool32 depthTestEnable;
        useDepth ? VK_TRUE : VK_FALSE,                              //  VkBool32 depthWriteEnable;
        VK_COMPARE_OP_LESS,                                         //  VkCompareOp depthCompareOp;
        VK_FALSE,                                                   //  VkBool32 depthBoundsTestEnable;
        useStencil ? VK_TRUE : VK_FALSE,                            //  VkBool32 stencilTestEnable;
        stencilOpState,                                             //  VkStencilOpState front;
        stencilOpState,                                             //  VkStencilOpState back;
        0.0f,                                                       //  float minDepthBounds;
        1.0f                                                        //  float maxDepthBounds;
    };
    const VkPipelineMultisampleStateCreateInfo multisampleState = {
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, //  VkStructureType sType;
        nullptr,                                                  //  const void* pNext;
        (VkPipelineMultisampleStateCreateFlags)0u,                //  VkPipelineMultisampleStateCreateFlags flags;
        sampleCountBits,                                          //  VkSampleCountFlagBits rasterizationSamples;
        VK_FALSE,                                                 //  VkBool32 sampleShadingEnable;
        0.0f,                                                     //  float minSampleShading;
        nullptr,                                                  //  const VkSampleMask* pSampleMask;
        VK_FALSE,                                                 //  VkBool32 alphaToCoverageEnable;
        VK_FALSE,                                                 //  VkBool32 alphaToOneEnable;
    };

    return makeGraphicsPipeline(
        vk,             //  const DeviceInterface&                            vk
        device,         //  const VkDevice                                    device
        pipelineLayout, //  const VkPipelineLayout                            pipelineLayout
        vertexModule,   //  const VkShaderModule                            vertexShaderModule
        VK_NULL_HANDLE, //  const VkShaderModule                            tessellationControlModule
        VK_NULL_HANDLE, //  const VkShaderModule                            tessellationEvalModule
        VK_NULL_HANDLE, //  const VkShaderModule                            geometryShaderModule
        fragmendModule, //  const VkShaderModule                            fragmentShaderModule
        renderPass,     //  const VkRenderPass                                renderPass
        viewports,      //  const std::vector<VkViewport>&                    viewports
        scissors,       //  const std::vector<VkRect2D>&                    scissors
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, //  const VkPrimitiveTopology                        topology
        subpass,                             //  const uint32_t                                    subpass
        0u,                                  //  const uint32_t                                    patchControlPoints
        nullptr,           //  const VkPipelineVertexInputStateCreateInfo*        vertexInputStateCreateInfo
        nullptr,           //  const VkPipelineRasterizationStateCreateInfo*    rasterizationStateCreateInfo
        &multisampleState, //  const VkPipelineMultisampleStateCreateInfo*        multisampleStateCreateInfo
        &pipelineDepthStencilStateInfo); //  const VkPipelineDepthStencilStateCreateInfo*    depthStencilStateCreateInfo
}

Move<VkRenderPass> makeRenderPass(
    const DeviceInterface &vk, const VkDevice device, const VkFormat colorFormat, const VkFormat depthStencilFormat,
    const VkSampleCountFlagBits colorSamples, const VkSampleCountFlagBits depthStencilSamples = VK_SAMPLE_COUNT_1_BIT,
    const VkAttachmentLoadOp loadOperation                 = VK_ATTACHMENT_LOAD_OP_CLEAR,
    const VkImageLayout finalLayoutColor                   = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    const VkImageLayout finalLayoutDepthStencil            = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
    const VkImageLayout subpassLayoutColor                 = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    const VkImageLayout subpassLayoutDepthStencil          = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
    const VkAllocationCallbacks *const allocationCallbacks = nullptr)
{
    const bool hasColor                           = colorFormat != VK_FORMAT_UNDEFINED;
    const bool hasDepthStencil                    = depthStencilFormat != VK_FORMAT_UNDEFINED;
    const bool hasColorResolve                    = hasColor && (colorSamples != VK_SAMPLE_COUNT_1_BIT);
    const bool hasDepthStencilResolve             = hasDepthStencil && (depthStencilSamples != VK_SAMPLE_COUNT_1_BIT);
    const VkImageLayout initialLayoutColor        = loadOperation == VK_ATTACHMENT_LOAD_OP_LOAD ?
                                                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL :
                                                        VK_IMAGE_LAYOUT_UNDEFINED;
    const VkImageLayout initialLayoutDepthStencil = loadOperation == VK_ATTACHMENT_LOAD_OP_LOAD ?
                                                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL :
                                                        VK_IMAGE_LAYOUT_UNDEFINED;
    const VkAttachmentDescription colorAttachmentDescription = {
        (VkAttachmentDescriptionFlags)0,  //  VkAttachmentDescriptionFlags flags;
        colorFormat,                      //  VkFormat format;
        colorSamples,                     //  VkSampleCountFlagBits samples;
        loadOperation,                    //  VkAttachmentLoadOp loadOp;
        VK_ATTACHMENT_STORE_OP_STORE,     //  VkAttachmentStoreOp storeOp;
        VK_ATTACHMENT_LOAD_OP_DONT_CARE,  //  VkAttachmentLoadOp stencilLoadOp;
        VK_ATTACHMENT_STORE_OP_DONT_CARE, //  VkAttachmentStoreOp stencilStoreOp;
        initialLayoutColor,               //  VkImageLayout initialLayout;
        finalLayoutColor                  //  VkImageLayout finalLayout;
    };
    const VkAttachmentDescription depthStencilAttachmentDescription = {
        (VkAttachmentDescriptionFlags)0, //  VkAttachmentDescriptionFlags flags;
        depthStencilFormat,              //  VkFormat format;
        depthStencilSamples,             //  VkSampleCountFlagBits samples;
        loadOperation,                   //  VkAttachmentLoadOp loadOp;
        VK_ATTACHMENT_STORE_OP_STORE,    //  VkAttachmentStoreOp storeOp;
        loadOperation,                   //  VkAttachmentLoadOp stencilLoadOp;
        VK_ATTACHMENT_STORE_OP_STORE,    //  VkAttachmentStoreOp stencilStoreOp;
        initialLayoutDepthStencil,       //  VkImageLayout initialLayout;
        finalLayoutDepthStencil          //  VkImageLayout finalLayout;
    };
    const VkAttachmentDescription colorResolveAttachmentDescription = {
        (VkAttachmentDescriptionFlags)0,  //  VkAttachmentDescriptionFlags flags;
        colorFormat,                      //  VkFormat format;
        VK_SAMPLE_COUNT_1_BIT,            //  VkSampleCountFlagBits samples;
        VK_ATTACHMENT_LOAD_OP_DONT_CARE,  //  VkAttachmentLoadOp loadOp;
        VK_ATTACHMENT_STORE_OP_STORE,     //  VkAttachmentStoreOp storeOp;
        VK_ATTACHMENT_LOAD_OP_DONT_CARE,  //  VkAttachmentLoadOp stencilLoadOp;
        VK_ATTACHMENT_STORE_OP_DONT_CARE, //  VkAttachmentStoreOp stencilStoreOp;
        initialLayoutColor,               //  VkImageLayout initialLayout;
        finalLayoutColor                  //  VkImageLayout finalLayout;
    };
    const VkAttachmentDescription depthStencilResolveAttachmentDescription = {
        (VkAttachmentDescriptionFlags)0, //  VkAttachmentDescriptionFlags flags;
        depthStencilFormat,              //  VkFormat format;
        VK_SAMPLE_COUNT_1_BIT,           //  VkSampleCountFlagBits samples;
        VK_ATTACHMENT_LOAD_OP_DONT_CARE, //  VkAttachmentLoadOp loadOp;
        VK_ATTACHMENT_STORE_OP_STORE,    //  VkAttachmentStoreOp storeOp;
        VK_ATTACHMENT_LOAD_OP_DONT_CARE, //  VkAttachmentLoadOp stencilLoadOp;
        VK_ATTACHMENT_STORE_OP_STORE,    //  VkAttachmentStoreOp stencilStoreOp;
        initialLayoutDepthStencil,       //  VkImageLayout initialLayout;
        finalLayoutDepthStencil          //  VkImageLayout finalLayout;
    };
    std::vector<VkAttachmentDescription> attachmentDescriptions;

    if (hasColor)
        attachmentDescriptions.push_back(colorAttachmentDescription);
    if (hasDepthStencil)
        attachmentDescriptions.push_back(depthStencilAttachmentDescription);
    if (hasColorResolve)
        attachmentDescriptions.push_back(colorResolveAttachmentDescription);
    if (hasDepthStencilResolve)
        attachmentDescriptions.push_back(depthStencilResolveAttachmentDescription);

    uint32_t attachmentCounter                     = 0;
    const VkAttachmentReference colorAttachmentRef = {
        hasColor ? attachmentCounter++ : 0u, //  uint32_t attachment;
        subpassLayoutColor                   //  VkImageLayout layout;
    };
    const VkAttachmentReference depthStencilAttachmentRef = {
        hasDepthStencil ? attachmentCounter++ : 0u, //  uint32_t attachment;
        subpassLayoutDepthStencil                   //  VkImageLayout layout;
    };
    const VkAttachmentReference colorResolveAttachmentRef = {
        hasColorResolve ? attachmentCounter++ : 0u, //  uint32_t attachment;
        subpassLayoutColor                          //  VkImageLayout layout;
    };

    if (hasDepthStencilResolve)
    {
        const VkImageAspectFlags colorAspectMask        = VK_IMAGE_ASPECT_COLOR_BIT;
        const VkImageAspectFlags depthStencilAspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        const VkAttachmentReference2 colorAttachmentRef2 =
            convertAttachmentReference(colorAttachmentRef, colorAspectMask);
        const VkAttachmentReference2 depthStencilAttachmentRef2 =
            convertAttachmentReference(depthStencilAttachmentRef, depthStencilAspectMask);
        const VkAttachmentReference2 colorResolveAttachmentRef2 =
            convertAttachmentReference(colorResolveAttachmentRef, colorAspectMask);
        const VkAttachmentReference2 depthStencilResolveAttachmentRef2 = {
            VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2,          //  VkStructureType sType;
            nullptr,                                           //  const void* pNext;
            hasDepthStencilResolve ? attachmentCounter++ : 0u, //  uint32_t attachment;
            subpassLayoutDepthStencil,                         //  VkImageLayout layout;
            depthStencilAspectMask                             //  VkImageAspectFlags aspectMask;
        };
        const VkSubpassDescriptionDepthStencilResolve subpassDescriptionDepthStencilResolve = {
            VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE, //  VkStructureType sType;
            nullptr,                                                     //  const void* pNext;
            VK_RESOLVE_MODE_SAMPLE_ZERO_BIT,                             //  VkResolveModeFlagBitsKHR depthResolveMode;
            VK_RESOLVE_MODE_SAMPLE_ZERO_BIT,   //  VkResolveModeFlagBitsKHR stencilResolveMode;
            &depthStencilResolveAttachmentRef2 //  const VkAttachmentReference2KHR* pDepthStencilResolveAttachment;
        };
        const VkSubpassDescription2 subpassDescription2 = {
            VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2,   //  VkStructureType sType;
            &subpassDescriptionDepthStencilResolve,    //  const void* pNext;
            (VkSubpassDescriptionFlags)0,              //  VkSubpassDescriptionFlags flags;
            VK_PIPELINE_BIND_POINT_GRAPHICS,           //  VkPipelineBindPoint pipelineBindPoint;
            0u,                                        //  uint32_t viewMask;
            0u,                                        //  uint32_t inputAttachmentCount;
            nullptr,                                   //  const VkAttachmentReference2* pInputAttachments;
            hasColor ? 1u : 0u,                        //  uint32_t colorAttachmentCount;
            hasColor ? &colorAttachmentRef2 : nullptr, //  const VkAttachmentReference2* pColorAttachments;
            hasColorResolve ? &colorResolveAttachmentRef2 :
                              nullptr, //  const VkAttachmentReference2* pResolveAttachments;
            hasDepthStencil ? &depthStencilAttachmentRef2 :
                              nullptr, //  const VkAttachmentReference2* pDepthStencilAttachment;
            0u,                        //  uint32_t preserveAttachmentCount;
            nullptr                    //  const uint32_t* pPreserveAttachments;
        };
        const std::vector<VkAttachmentDescription2> attachmentDescriptions2 =
            convertAttachmentDescriptions(attachmentDescriptions);
        const VkRenderPassCreateInfo2 renderPassInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2, //  VkStructureType sType;
            nullptr,                                     //  const void* pNext;
            (VkRenderPassCreateFlags)0,                  //  VkRenderPassCreateFlags flags;
            (uint32_t)attachmentDescriptions2.size(),    //  uint32_t attachmentCount;
            &attachmentDescriptions2[0],                 //  const VkAttachmentDescription2* pAttachments;
            1u,                                          //  uint32_t subpassCount;
            &subpassDescription2,                        //  const VkSubpassDescription2* pSubpasses;
            0u,                                          //  uint32_t dependencyCount;
            nullptr,                                     //  const VkSubpassDependency2* pDependencies;
            0u,                                          //  uint32_t correlatedViewMaskCount;
            nullptr                                      //  const uint32_t* pCorrelatedViewMasks;
        };

        return createRenderPass2(vk, device, &renderPassInfo, allocationCallbacks);
    }
    else
    {
        const VkSubpassDescription subpassDescription = {
            (VkSubpassDescriptionFlags)0,             //  VkSubpassDescriptionFlags flags;
            VK_PIPELINE_BIND_POINT_GRAPHICS,          //  VkPipelineBindPoint pipelineBindPoint;
            0u,                                       //  uint32_t inputAttachmentCount;
            nullptr,                                  //  const VkAttachmentReference* pInputAttachments;
            hasColor ? 1u : 0u,                       //  uint32_t colorAttachmentCount;
            hasColor ? &colorAttachmentRef : nullptr, //  const VkAttachmentReference* pColorAttachments;
            hasColorResolve ? &colorResolveAttachmentRef :
                              nullptr, //  const VkAttachmentReference* pResolveAttachments;
            hasDepthStencil ? &depthStencilAttachmentRef :
                              nullptr, //  const VkAttachmentReference* pDepthStencilAttachment;
            0u,                        //  uint32_t preserveAttachmentCount;
            nullptr                    //  const uint32_t* pPreserveAttachments;
        };
        const VkRenderPassCreateInfo renderPassInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, //  VkStructureType sType;
            nullptr,                                   //  const void* pNext;
            (VkRenderPassCreateFlags)0,                //  VkRenderPassCreateFlags flags;
            (uint32_t)attachmentDescriptions.size(),   //  uint32_t attachmentCount;
            &attachmentDescriptions[0],                //  const VkAttachmentDescription* pAttachments;
            1u,                                        //  uint32_t subpassCount;
            &subpassDescription,                       //  const VkSubpassDescription* pSubpasses;
            0u,                                        //  uint32_t dependencyCount;
            nullptr                                    //  const VkSubpassDependency* pDependencies;
        };

        return createRenderPass(vk, device, &renderPassInfo, allocationCallbacks);
    }
}

Move<VkRenderPass> makeRenderPass(const DeviceInterface &vk, const VkDevice device, const VkFormat colorFormat,
                                  const VkAllocationCallbacks *const allocationCallbacks)
{
    const VkAttachmentDescription attachmentDescriptions[] = {
        {
            (VkAttachmentDescriptionFlags)0,  //  VkAttachmentDescriptionFlags flags;
            colorFormat,                      //  VkFormat format;
            VK_SAMPLE_COUNT_1_BIT,            //  VkSampleCountFlagBits samples;
            VK_ATTACHMENT_LOAD_OP_CLEAR,      //  VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE,     //  VkAttachmentStoreOp storeOp;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,  //  VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_DONT_CARE, //  VkAttachmentStoreOp stencilStoreOp;
            VK_IMAGE_LAYOUT_UNDEFINED,        //  VkImageLayout initialLayout;
            VK_IMAGE_LAYOUT_GENERAL           //  VkImageLayout finalLayout;
        },
        {
            (VkAttachmentDescriptionFlags)0,  //  VkAttachmentDescriptionFlags flags;
            colorFormat,                      //  VkFormat format;
            VK_SAMPLE_COUNT_1_BIT,            //  VkSampleCountFlagBits samples;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,  //  VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE,     //  VkAttachmentStoreOp storeOp;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,  //  VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_DONT_CARE, //  VkAttachmentStoreOp stencilStoreOp;
            VK_IMAGE_LAYOUT_UNDEFINED,        //  VkImageLayout initialLayout;
            VK_IMAGE_LAYOUT_GENERAL           //  VkImageLayout finalLayout;
        },
    };
    const VkAttachmentReference colorAttachmentRef0 = {
        0u,                     //  uint32_t attachment;
        VK_IMAGE_LAYOUT_GENERAL //  VkImageLayout layout;
    };
    const VkAttachmentReference inputAttachmentRef1 = {
        0u,                     //  uint32_t attachment;
        VK_IMAGE_LAYOUT_GENERAL //  VkImageLayout layout;
    };
    const VkAttachmentReference colorAttachmentRef1 = {
        1u,                     //  uint32_t attachment;
        VK_IMAGE_LAYOUT_GENERAL //  VkImageLayout layout;
    };
    const VkSubpassDescription subpassDescriptions[] = {
        {
            (VkSubpassDescriptionFlags)0,    //  VkSubpassDescriptionFlags flags;
            VK_PIPELINE_BIND_POINT_GRAPHICS, //  VkPipelineBindPoint pipelineBindPoint;
            0u,                              //  uint32_t inputAttachmentCount;
            nullptr,                         //  const VkAttachmentReference* pInputAttachments;
            1u,                              //  uint32_t colorAttachmentCount;
            &colorAttachmentRef0,            //  const VkAttachmentReference* pColorAttachments;
            nullptr,                         //  const VkAttachmentReference* pResolveAttachments;
            nullptr,                         //  const VkAttachmentReference* pDepthStencilAttachment;
            0u,                              //  uint32_t preserveAttachmentCount;
            nullptr                          //  const uint32_t* pPreserveAttachments;
        },
        {
            (VkSubpassDescriptionFlags)0,    //  VkSubpassDescriptionFlags flags;
            VK_PIPELINE_BIND_POINT_GRAPHICS, //  VkPipelineBindPoint pipelineBindPoint;
            1u,                              //  uint32_t inputAttachmentCount;
            &inputAttachmentRef1,            //  const VkAttachmentReference* pInputAttachments;
            1u,                              //  uint32_t colorAttachmentCount;
            &colorAttachmentRef1,            //  const VkAttachmentReference* pColorAttachments;
            nullptr,                         //  const VkAttachmentReference* pResolveAttachments;
            nullptr,                         //  const VkAttachmentReference* pDepthStencilAttachment;
            0u,                              //  uint32_t preserveAttachmentCount;
            nullptr                          //  const uint32_t* pPreserveAttachments;
        },
    };
    const VkSubpassDependency subpassDependency = {
        0,                                             //  uint32_t srcSubpass;
        1u,                                            //  uint32_t dstSubpass;
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, //  VkPipelineStageFlags srcStageMask;
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,         //  VkPipelineStageFlags dstStageMask;
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,          //  VkAccessFlags srcAccessMask;
        VK_ACCESS_INPUT_ATTACHMENT_READ_BIT,           //  VkAccessFlags dstAccessMask;
        VK_DEPENDENCY_VIEW_LOCAL_BIT,                  //  VkDependencyFlags dependencyFlags;
    };
    const VkRenderPassCreateInfo renderPassInfo = {
        VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,  //  VkStructureType sType;
        nullptr,                                    //  const void* pNext;
        (VkRenderPassCreateFlags)0,                 //  VkRenderPassCreateFlags flags;
        DE_LENGTH_OF_ARRAY(attachmentDescriptions), //  uint32_t attachmentCount;
        &attachmentDescriptions[0],                 //  const VkAttachmentDescription* pAttachments;
        DE_LENGTH_OF_ARRAY(subpassDescriptions),    //  uint32_t subpassCount;
        &subpassDescriptions[0],                    //  const VkSubpassDescription* pSubpasses;
        1u,                                         //  uint32_t dependencyCount;
        &subpassDependency                          //  const VkSubpassDependency* pDependencies;
    };

    return createRenderPass(vk, device, &renderPassInfo, allocationCallbacks);
}

Move<VkRenderPass> makeSingleAttachmentRenderPass(const DeviceInterface &vk, const VkDevice device,
                                                  const VkFormat colorFormat,
                                                  const VkAllocationCallbacks *const allocationCallbacks)
{
    const VkAttachmentDescription attachmentDescriptions[] = {
        {
            (VkAttachmentDescriptionFlags)0,  //  VkAttachmentDescriptionFlags flags;
            colorFormat,                      //  VkFormat format;
            VK_SAMPLE_COUNT_1_BIT,            //  VkSampleCountFlagBits samples;
            VK_ATTACHMENT_LOAD_OP_CLEAR,      //  VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE,     //  VkAttachmentStoreOp storeOp;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,  //  VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_DONT_CARE, //  VkAttachmentStoreOp stencilStoreOp;
            VK_IMAGE_LAYOUT_UNDEFINED,        //  VkImageLayout initialLayout;
            VK_IMAGE_LAYOUT_GENERAL           //  VkImageLayout finalLayout;
        },
    };
    const VkAttachmentReference colorAttachmentRef0 = {
        0u,                     //  uint32_t attachment;
        VK_IMAGE_LAYOUT_GENERAL //  VkImageLayout layout;
    };
    const VkSubpassDescription subpassDescriptions[] = {{
        (VkSubpassDescriptionFlags)0,    //  VkSubpassDescriptionFlags flags;
        VK_PIPELINE_BIND_POINT_GRAPHICS, //  VkPipelineBindPoint pipelineBindPoint;
        0u,                              //  uint32_t inputAttachmentCount;
        nullptr,                         //  const VkAttachmentReference* pInputAttachments;
        1u,                              //  uint32_t colorAttachmentCount;
        &colorAttachmentRef0,            //  const VkAttachmentReference* pColorAttachments;
        nullptr,                         //  const VkAttachmentReference* pResolveAttachments;
        nullptr,                         //  const VkAttachmentReference* pDepthStencilAttachment;
        0u,                              //  uint32_t preserveAttachmentCount;
        nullptr                          //  const uint32_t* pPreserveAttachments;
    }};
    const VkRenderPassCreateInfo renderPassInfo      = {
        VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,  //  VkStructureType sType;
        nullptr,                                    //  const void* pNext;
        (VkRenderPassCreateFlags)0,                 //  VkRenderPassCreateFlags flags;
        DE_LENGTH_OF_ARRAY(attachmentDescriptions), //  uint32_t attachmentCount;
        &attachmentDescriptions[0],                 //  const VkAttachmentDescription* pAttachments;
        DE_LENGTH_OF_ARRAY(subpassDescriptions),    //  uint32_t subpassCount;
        &subpassDescriptions[0],                    //  const VkSubpassDescription* pSubpasses;
        0u,                                         //  uint32_t dependencyCount;
        nullptr                                     //  const VkSubpassDependency* pDependencies;
    };

    return createRenderPass(vk, device, &renderPassInfo, allocationCallbacks);
}

#ifndef CTS_USES_VULKANSC
Move<VkRenderPass> makeMultisampledRenderToSingleSampledRenderPass(const DeviceInterface &vk, const VkDevice device,
                                                                   const VkFormat colorFormat,
                                                                   const VkSampleCountFlagBits rasterizationSamples)
{
    VkAttachmentDescription2 attachmentDescription = initVulkanStructure();
    attachmentDescription.format                   = colorFormat;
    attachmentDescription.samples                  = VK_SAMPLE_COUNT_1_BIT;
    attachmentDescription.loadOp                   = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachmentDescription.storeOp                  = VK_ATTACHMENT_STORE_OP_STORE;
    attachmentDescription.stencilLoadOp            = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachmentDescription.stencilStoreOp           = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachmentDescription.initialLayout            = VK_IMAGE_LAYOUT_UNDEFINED;
    attachmentDescription.finalLayout              = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference2 colorAttachmentRef = initVulkanStructure();
    colorAttachmentRef.attachment             = 0u;
    colorAttachmentRef.layout                 = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAttachmentRef.aspectMask             = VK_IMAGE_ASPECT_COLOR_BIT;

    VkMultisampledRenderToSingleSampledInfoEXT multisampledRenderToSingleSampledInfo = initVulkanStructure();
    multisampledRenderToSingleSampledInfo.multisampledRenderToSingleSampledEnable    = VK_TRUE;
    multisampledRenderToSingleSampledInfo.rasterizationSamples                       = rasterizationSamples;

    VkSubpassDescription2 subpassDescription = initVulkanStructure(&multisampledRenderToSingleSampledInfo);
    subpassDescription.pipelineBindPoint     = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpassDescription.colorAttachmentCount  = 1u;
    subpassDescription.pColorAttachments     = &colorAttachmentRef;

    VkRenderPassCreateInfo2 renderPassInfo = initVulkanStructure();
    renderPassInfo.attachmentCount         = 1u;
    renderPassInfo.pAttachments            = &attachmentDescription;
    renderPassInfo.subpassCount            = 1u;
    renderPassInfo.pSubpasses              = &subpassDescription;

    return createRenderPass2(vk, device, &renderPassInfo);
}
#endif // CTS_USES_VULKANSC

VkImageCreateInfo makeImageCreateInfo(const VkFormat format, const VkExtent2D size, const VkImageUsageFlags usage,
                                      VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT)
{
    const VkExtent3D extent = {size.width, size.height, 1u};
    return {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                             // const void* pNext;
        0u,                                  // VkImageCreateFlags flags;
        VK_IMAGE_TYPE_2D,                    // VkImageType imageType;
        format,                              // VkFormat format;
        extent,                              // VkExtent3D extent;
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
}

Move<VkFramebuffer> makeFramebuffer(const DeviceInterface &vk, const VkDevice device, const VkRenderPass renderPass,
                                    const VkExtent2D &renderSize, const VkFormat *colorFormat,
                                    const VkImageUsageFlags colorUsage, const VkFormat *dsFormat,
                                    const bool extendedFlags,
                                    const VkImageUsageFlags dsUsage     = static_cast<VkImageUsageFlags>(0),
                                    const AspectFlags resolveAspects    = ASPECT_NONE,
                                    const uint32_t inputAttachmentCount = 0, const VkImageCreateFlags colorFlags = 0u)
{
    (void)extendedFlags;
    std::vector<VkFramebufferAttachmentImageInfo> framebufferAttachmentImageInfos;
    {
        const bool colorResolve        = (resolveAspects & ASPECT_COLOR) != 0;
        const bool depthStencilResolve = (resolveAspects & ASPECT_DEPTH_STENCIL) != 0;

        DE_ASSERT(colorFormat != nullptr);
        DE_ASSERT(dsFormat != nullptr);

        if (*colorFormat != VK_FORMAT_UNDEFINED)
        {
            VkFramebufferAttachmentImageInfo framebufferAttachmentImageInfo = {
                VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENT_IMAGE_INFO, //  VkStructureType sType;
                nullptr,                                             //  const void* pNext;
                colorFlags,                                          //  VkImageCreateFlags flags;
                colorUsage,                                          //  VkImageUsageFlags usage;
                renderSize.width,                                    //  uint32_t width;
                renderSize.height,                                   //  uint32_t height;
                1u,                                                  //  uint32_t layerCount;
                1u,                                                  //  uint32_t viewFormatCount;
                colorFormat                                          //  const VkFormat* pViewFormats;
            };

            framebufferAttachmentImageInfos.push_back(framebufferAttachmentImageInfo);
        }

        if (*dsFormat != VK_FORMAT_UNDEFINED)
        {
            const VkFramebufferAttachmentImageInfo framebufferAttachmentImageInfo = {
                VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENT_IMAGE_INFO, //  VkStructureType sType;
                nullptr,                                             //  const void* pNext;
                (VkImageCreateFlags)0u,                              //  VkImageCreateFlags flags;
                dsUsage,                                             //  VkImageUsageFlags usage;
                renderSize.width,                                    //  uint32_t width;
                renderSize.height,                                   //  uint32_t height;
                1u,                                                  //  uint32_t layerCount;
                1u,                                                  //  uint32_t viewFormatCount;
                dsFormat                                             //  const VkFormat* pViewFormats;
            };

            framebufferAttachmentImageInfos.push_back(framebufferAttachmentImageInfo);
        }

        if (colorResolve)
        {
            const VkFramebufferAttachmentImageInfo framebufferAttachmentImageInfo = {
                VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENT_IMAGE_INFO, //  VkStructureType sType;
                nullptr,                                             //  const void* pNext;
                (VkImageCreateFlags)0u,                              //  VkImageCreateFlags flags;
                colorUsage,                                          //  VkImageUsageFlags usage;
                renderSize.width,                                    //  uint32_t width;
                renderSize.height,                                   //  uint32_t height;
                1u,                                                  //  uint32_t layerCount;
                1u,                                                  //  uint32_t viewFormatCount;
                colorFormat                                          //  const VkFormat* pViewFormats;
            };

            DE_ASSERT(*colorFormat != VK_FORMAT_UNDEFINED);

            framebufferAttachmentImageInfos.push_back(framebufferAttachmentImageInfo);
        }

        if (depthStencilResolve)
        {
            const VkFramebufferAttachmentImageInfo framebufferAttachmentImageInfo = {
                VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENT_IMAGE_INFO, //  VkStructureType sType;
                nullptr,                                             //  const void* pNext;
                (VkImageCreateFlags)0u,                              //  VkImageCreateFlags flags;
                dsUsage,                                             //  VkImageUsageFlags usage;
                renderSize.width,                                    //  uint32_t width;
                renderSize.height,                                   //  uint32_t height;
                1u,                                                  //  uint32_t layerCount;
                1u,                                                  //  uint32_t viewFormatCount;
                dsFormat                                             //  const VkFormat* pViewFormats;
            };

            DE_ASSERT(*dsFormat != VK_FORMAT_UNDEFINED);

            framebufferAttachmentImageInfos.push_back(framebufferAttachmentImageInfo);
        }

        for (uint32_t inputAttachmentNdx = 0; inputAttachmentNdx < inputAttachmentCount; ++inputAttachmentNdx)
        {
            const VkFramebufferAttachmentImageInfo framebufferAttachmentImageInfo = {
                VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENT_IMAGE_INFO, //  VkStructureType sType;
                nullptr,                                             //  const void* pNext;
                (VkImageCreateFlags)0u,                              //  VkImageCreateFlags flags;
                colorUsage | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT,    //  VkImageUsageFlags usage;
                renderSize.width,                                    //  uint32_t width;
                renderSize.height,                                   //  uint32_t height;
                1u,                                                  //  uint32_t layerCount;
                1u,                                                  //  uint32_t viewFormatCount;
                colorFormat                                          //  const VkFormat* pViewFormats;
            };

            framebufferAttachmentImageInfos.push_back(framebufferAttachmentImageInfo);
        }
    }

#ifndef CTS_USES_VULKANSC
    std::vector<VkImageCreateFlags2CreateInfoKHR> createFlags2Infos;
    std::vector<VkImageUsageFlags2CreateInfoKHR> usageFlags2Infos;
    if (extendedFlags)
    {
        createFlags2Infos.resize(framebufferAttachmentImageInfos.size());
        usageFlags2Infos.resize(framebufferAttachmentImageInfos.size());

        for (size_t i = 0; i < framebufferAttachmentImageInfos.size(); ++i)
        {
            const VkImageCreateFlags2CreateInfoKHR createFlags2Info = {
                VK_STRUCTURE_TYPE_IMAGE_CREATE_FLAGS_2_CREATE_INFO_KHR,
                nullptr,
                (VkImageCreateFlags2KHR)framebufferAttachmentImageInfos[i].flags,
            };
            const VkImageUsageFlags2CreateInfoKHR usageFlags2Info = {
                VK_STRUCTURE_TYPE_IMAGE_USAGE_FLAGS_2_CREATE_INFO_KHR,
                nullptr,
                (VkImageUsageFlags2KHR)framebufferAttachmentImageInfos[i].usage,
            };
            createFlags2Infos[i] = createFlags2Info;
            usageFlags2Infos[i]  = usageFlags2Info;

            if (createFlags2Infos[i].flags != 0)
                usageFlags2Infos[i].pNext = &createFlags2Infos[i];

            framebufferAttachmentImageInfos[i].pNext = &usageFlags2Infos[i];

            framebufferAttachmentImageInfos[i].flags = 0u;
            framebufferAttachmentImageInfos[i].usage = 0u;
        }
    }
#endif

    const uint32_t attachmentCount = static_cast<uint32_t>(framebufferAttachmentImageInfos.size());
    const VkFramebufferAttachmentsCreateInfo framebufferAttachmentsCreateInfo = {
        VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENTS_CREATE_INFO, //  VkStructureType sType;
        nullptr,                                               //  const void* pNext;
        attachmentCount,                                       //  uint32_t attachmentImageInfoCount;
        &framebufferAttachmentImageInfos[0] //  const VkFramebufferAttachmentImageInfo* pAttachmentImageInfos;
    };
    const VkFramebufferCreateInfo framebufferInfo = {
        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, //  VkStructureType sType;
        &framebufferAttachmentsCreateInfo,         //  const void* pNext;
        VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT,       //  VkFramebufferCreateFlags flags;
        renderPass,                                //  VkRenderPass renderPass;
        attachmentCount,                           //  uint32_t attachmentCount;
        nullptr,                                   //  const VkImageView* pAttachments;
        renderSize.width,                          //  uint32_t width;
        renderSize.height,                         //  uint32_t height;
        1u,                                        //  uint32_t layers;
    };

    return createFramebuffer(vk, device, &framebufferInfo);
}

Move<VkFramebuffer> makeVerifyFramebuffer(const DeviceInterface &vk, const VkDevice device,
                                          const VkRenderPass renderPass, const VkImageView colorAttachment,
                                          const VkExtent2D &renderSize, const uint32_t layers = 1u)
{
    const VkFramebufferCreateInfo framebufferInfo = {
        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, //  VkStructureType sType;
        nullptr,                                   //  const void* pNext;
        (VkFramebufferCreateFlags)0,               //  VkFramebufferCreateFlags flags;
        renderPass,                                //  VkRenderPass renderPass;
        1u,                                        //  uint32_t attachmentCount;
        &colorAttachment,                          //  const VkImageView* pAttachments;
        renderSize.width,                          //  uint32_t width;
        renderSize.height,                         //  uint32_t height;
        layers,                                    //  uint32_t layers;
    };

    return createFramebuffer(vk, device, &framebufferInfo);
}

Move<VkPipelineLayout> makeVerifyPipelineLayout(const DeviceInterface &vk, const VkDevice device,
                                                const VkDescriptorSetLayout descriptorSetLayout)
{
    const VkPushConstantRange pushConstantRanges = {
        VK_SHADER_STAGE_FRAGMENT_BIT, //  VkShaderStageFlags stageFlags;
        0u,                           //  uint32_t offset;
        sizeof(uint32_t)              //  uint32_t size;
    };
    const VkPipelineLayoutCreateInfo pipelineLayoutCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, //  VkStructureType sType;
        nullptr,                                       //  const void* pNext;
        (VkPipelineLayoutCreateFlags)0,                //  VkPipelineLayoutCreateFlags flags;
        1u,                                            //  uint32_t setLayoutCount;
        &descriptorSetLayout,                          //  const VkDescriptorSetLayout* pSetLayouts;
        1u,                                            //  uint32_t pushConstantRangeCount;
        &pushConstantRanges,                           //  const VkPushConstantRange* pPushConstantRanges;
    };
    return createPipelineLayout(vk, device, &pipelineLayoutCreateInfo);
}

Move<VkRenderPass> makeVerifyRenderPass(const DeviceInterface &vk, const VkDevice device, const VkFormat colorFormat)
{
    return makeRenderPass(vk, device, colorFormat);
}

VkImageMemoryBarrier makeImageMemoryBarrier(const VkAccessFlags srcAccessMask, const VkAccessFlags dstAccessMask,
                                            const VkImageLayout oldLayout, const VkImageLayout newLayout,
                                            const VkImage image, const VkImageSubresourceRange subresourceRange)
{
    const VkImageMemoryBarrier barrier = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
        nullptr,                                // const void* pNext;
        srcAccessMask,                          // VkAccessFlags outputMask;
        dstAccessMask,                          // VkAccessFlags inputMask;
        oldLayout,                              // VkImageLayout oldLayout;
        newLayout,                              // VkImageLayout newLayout;
        VK_QUEUE_FAMILY_IGNORED,                // uint32_t srcQueueFamilyIndex;
        VK_QUEUE_FAMILY_IGNORED,                // uint32_t destQueueFamilyIndex;
        image,                                  // VkImage image;
        subresourceRange,                       // VkImageSubresourceRange subresourceRange;
    };
    return barrier;
}

VkBufferMemoryBarrier makeBufferMemoryBarrier(const VkAccessFlags srcAccessMask, const VkAccessFlags dstAccessMask,
                                              const VkBuffer buffer, const VkDeviceSize offset,
                                              const VkDeviceSize bufferSizeBytes)
{
    const VkBufferMemoryBarrier barrier = {
        VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, //  VkStructureType sType;
        nullptr,                                 //  const void* pNext;
        srcAccessMask,                           //  VkAccessFlags srcAccessMask;
        dstAccessMask,                           //  VkAccessFlags dstAccessMask;
        VK_QUEUE_FAMILY_IGNORED,                 //  uint32_t srcQueueFamilyIndex;
        VK_QUEUE_FAMILY_IGNORED,                 //  uint32_t destQueueFamilyIndex;
        buffer,                                  //  VkBuffer buffer;
        offset,                                  //  VkDeviceSize offset;
        bufferSizeBytes,                         //  VkDeviceSize size;
    };
    return barrier;
}

Move<VkSampler> makeSampler(const DeviceInterface &vk, const VkDevice &device)
{
    const VkSamplerCreateInfo createInfo = {
        VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,   //  VkStructureType sType;
        nullptr,                                 //  const void* pNext;
        0u,                                      //  VkSamplerCreateFlags flags;
        VK_FILTER_NEAREST,                       //  VkFilter magFilter;
        VK_FILTER_NEAREST,                       //  VkFilter minFilter;
        VK_SAMPLER_MIPMAP_MODE_LINEAR,           //  VkSamplerMipmapMode mipmapMode;
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   //  VkSamplerAddressMode addressModeU;
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   //  VkSamplerAddressMode addressModeV;
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   //  VkSamplerAddressMode addressModeW;
        0.0f,                                    //  float mipLodBias;
        VK_FALSE,                                //  VkBool32 anisotropyEnable;
        1.0f,                                    //  float maxAnisotropy;
        VK_FALSE,                                //  VkBool32 compareEnable;
        VK_COMPARE_OP_ALWAYS,                    //  VkCompareOp compareOp;
        0.0f,                                    //  float minLod;
        0.0f,                                    //  float maxLod;
        VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, //  VkBorderColor borderColor;
        VK_FALSE                                 //  VkBool32 unnormalizedCoordinates;
    };

    return createSampler(vk, device, &createInfo);
}

void fillBuffer(const DeviceInterface &vk, const VkDevice device, Allocation &bufferAlloc, const void *data,
                const VkDeviceSize dataSize)
{
    const VkMappedMemoryRange memRange = {
        VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, //  VkStructureType sType;
        nullptr,                               //  const void* pNext;
        bufferAlloc.getMemory(),               //  VkDeviceMemory memory;
        bufferAlloc.getOffset(),               //  VkDeviceSize offset;
        VK_WHOLE_SIZE                          //  VkDeviceSize size;
    };
    const uint32_t dataSize32 = static_cast<uint32_t>(dataSize);

    std::memcpy(bufferAlloc.getHostPtr(), data, dataSize32);
    VK_CHECK(vk.flushMappedMemoryRanges(device, 1u, &memRange));
}

std::vector<float> getFullQuadVertices(void)
{
    return {
        -1.0f, -1.0f, 0.0f, 1.0f, -1.0f, +1.0f, 0.0f, 1.0f, +1.0f, -1.0f, 0.0f, 1.0f,
        -1.0f, +1.0f, 0.0f, 1.0f, +1.0f, -1.0f, 0.0f, 1.0f, +1.0f, +1.0f, 0.0f, 1.0f,
    };
}

VkFormat getStencilBufferFormat(VkFormat depthStencilImageFormat)
{
    const tcu::TextureFormat tcuFormat = mapVkFormat(depthStencilImageFormat);
    const VkFormat result = (tcuFormat.order == tcu::TextureFormat::S || tcuFormat.order == tcu::TextureFormat::DS) ?
                                VK_FORMAT_S8_UINT :
                                VK_FORMAT_UNDEFINED;

    DE_ASSERT(result != VK_FORMAT_UNDEFINED);

    return result;
}

static MovePtr<tcu::TextureLevel> convertDepthToColor(const tcu::TextureFormat &dataFormat, const int width,
                                                      const int height, const void *data,
                                                      const tcu::TextureFormat &targetFormat)
{
    const tcu::ConstPixelBufferAccess srcImage(dataFormat, width, height, 1u, data);
    MovePtr<tcu::TextureLevel> dstImage(new tcu::TextureLevel(targetFormat, width, height, 1u));
    tcu::PixelBufferAccess dstAccess(dstImage->getAccess());

    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++)
        {
            const float depth     = srcImage.getPixDepth(x, y);
            const tcu::Vec4 color = tcu::Vec4(depth, depth, depth, 1.0f);

            dstAccess.setPixel(color, x, y);
        }

    return dstImage;
}

static MovePtr<tcu::TextureLevel> convertStencilToColor(const tcu::TextureFormat &dataFormat, const int width,
                                                        const int height, const void *data,
                                                        const tcu::TextureFormat &targetFormat)
{
    const int maxValue(4);
    const tcu::ConstPixelBufferAccess srcImage(dataFormat, width, height, 1u, data);
    MovePtr<tcu::TextureLevel> dstImage(new tcu::TextureLevel(targetFormat, width, height, 1u));
    tcu::PixelBufferAccess dstAccess(dstImage->getAccess());

    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++)
        {
            const int stencilInt  = srcImage.getPixStencil(x, y);
            const float stencil   = (stencilInt < maxValue) ? float(stencilInt) / float(maxValue) : 1.0f;
            const tcu::Vec4 color = tcu::Vec4(stencil, stencil, stencil, 1.0f);

            dstAccess.setPixel(color, x, y);
        }

    return dstImage;
}

class ColorImagelessTestInstance : public TestInstance
{
public:
    ColorImagelessTestInstance(Context &context, const TestParameters &parameters);

protected:
    virtual tcu::TestStatus iterate(void);

    virtual std::vector<float> getVertices(void);
    void readOneSampleFromMultisampleImage(const VkFormat srcFormat, const Unique<VkImage> &srcImage,
                                           const uint32_t sampleID, const VkFormat dstFormat,
                                           const Unique<VkImage> &dstImage, const Unique<VkBuffer> &dstBuffer,
                                           const AspectFlags aspect);
    virtual MovePtr<tcu::TextureLevel> generateReferenceImage(const tcu::TextureFormat &textureFormat,
                                                              const AspectFlags aspectFlags, const uint32_t sample,
                                                              const uint32_t subpass);
    virtual bool verifyBuffer(const UniquePtr<Allocation> &bufAlloc, const VkFormat bufferFormat,
                              const std::string &name, const AspectFlags aspectFlags, const uint32_t sample = NO_SAMPLE,
                              const uint32_t subpass = NO_SUBPASS);
    virtual bool verifyBufferInternal(const void *resultData, const tcu::TextureFormat &textureFormat,
                                      const tcu::TextureLevel &referenceImage, const std::string &name);

    const VkExtent2D m_imageExtent2D;
    const TestParameters m_parameters;
    VkImageUsageFlags m_colorImageUsage;
};

ColorImagelessTestInstance::ColorImagelessTestInstance(Context &context, const TestParameters &parameters)
    : TestInstance(context)
    , m_imageExtent2D(makeExtent2D(32u, 32u))
    , m_parameters(parameters)
    , m_colorImageUsage(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                        VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)
{
}

void ColorImagelessTestInstance::readOneSampleFromMultisampleImage(
    const VkFormat srcFormat, const Unique<VkImage> &srcImage, const uint32_t sampleID, const VkFormat dstFormat,
    const Unique<VkImage> &dstImage, const Unique<VkBuffer> &dstBuffer, const AspectFlags aspect)
{
    const DeviceInterface &vk       = m_context.getDeviceInterface();
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue             = m_context.getUniversalQueue();
    Allocator &allocator            = m_context.getDefaultAllocator();

    const tcu::Vec4 clearColor                   = tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    const bool color                             = ((aspect & ASPECT_COLOR) != 0);
    const bool depth                             = ((aspect & ASPECT_DEPTH) != 0);
    const bool stencil                           = ((aspect & ASPECT_STENCIL) != 0);
    const VkImageAspectFlags srcAspect           = color ? VK_IMAGE_ASPECT_COLOR_BIT :
                                                   depth ? VK_IMAGE_ASPECT_DEPTH_BIT :
                                                           VK_IMAGE_ASPECT_STENCIL_BIT;
    const VkImageSubresourceRange srcSubresRange = makeImageSubresourceRange(srcAspect, 0u, 1u, 0u, 1u);
    const Unique<VkImageView> srcImageView(
        makeImageView(vk, device, *srcImage, VK_IMAGE_VIEW_TYPE_2D, srcFormat, srcSubresRange));

    const VkImageAspectFlags dstAspect           = VK_IMAGE_ASPECT_COLOR_BIT;
    const VkImageSubresourceRange dstSubresRange = makeImageSubresourceRange(dstAspect, 0u, 1u, 0u, 1u);
    const Unique<VkImageView> dstAttachment(
        makeImageView(vk, device, *dstImage, VK_IMAGE_VIEW_TYPE_2D, dstFormat, dstSubresRange));

    const std::string fragModuleInfix = color ? "-color" : depth ? "-depth" : stencil ? "-stencil" : "";
    const Unique<VkShaderModule> vertModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("demultisample-vert"), 0u));
    const Unique<VkShaderModule> fragModule(createShaderModule(
        vk, device, m_context.getBinaryCollection().get("demultisample" + fragModuleInfix + "-frag"), 0u));
    const Unique<VkRenderPass> renderPass(makeVerifyRenderPass(vk, device, dstFormat));
    const Unique<VkFramebuffer> framebuffer(
        makeVerifyFramebuffer(vk, device, *renderPass, *dstAttachment, m_imageExtent2D));

    const VkDescriptorType samplerDescType(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    const Unique<VkSampler> sampler(makeSampler(vk, device));
    const Unique<VkDescriptorSetLayout> descriptorSetLayout(
        DescriptorSetLayoutBuilder()
            .addSingleSamplerBinding(samplerDescType, VK_SHADER_STAGE_FRAGMENT_BIT, &sampler.get())
            .build(vk, device));
    const Unique<VkDescriptorPool> descriptorPool(
        DescriptorPoolBuilder()
            .addType(samplerDescType)
            .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u));
    const Unique<VkDescriptorSet> descriptorSet(makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayout));
    const VkDescriptorImageInfo imageDescriptorInfo(
        makeDescriptorImageInfo(VK_NULL_HANDLE, *srcImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL));

    DescriptorSetUpdateBuilder()
        .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u), samplerDescType,
                     &imageDescriptorInfo)
        .update(vk, device);

    const Unique<VkPipelineLayout> pipelineLayout(makeVerifyPipelineLayout(vk, device, *descriptorSetLayout));
    const Unique<VkPipeline> pipeline(
        makeGraphicsPipeline(vk, device, *pipelineLayout, *renderPass, *vertModule, *fragModule, m_imageExtent2D));
    const Unique<VkCommandPool> cmdPool(
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    const std::vector<float> vertexArray(getFullQuadVertices());
    const uint32_t vertexCount(static_cast<uint32_t>(vertexArray.size() / 4u));
    const VkDeviceSize vertexArraySize(vertexArray.size() * sizeof(vertexArray[0]));
    const Unique<VkBuffer> vertexBuffer(makeBuffer(vk, device, vertexArraySize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));
    const UniquePtr<Allocation> vertexBufferAlloc(
        bindBuffer(vk, device, allocator, *vertexBuffer, MemoryRequirement::HostVisible));
    const VkDeviceSize vertexBufferOffset(0u);

    fillBuffer(vk, device, *vertexBufferAlloc, &vertexArray[0], vertexArraySize);

    beginCommandBuffer(vk, *cmdBuffer);
    {
        if (sampleID == 0)
        {
            if (color)
            {
                const VkImageMemoryBarrier preCopyBarrier =
                    makeImageMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                                           VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, *srcImage, srcSubresRange);

                vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u,
                                      &preCopyBarrier);
            }
            else if (depth)
            {
                const VkImageSubresourceRange preCopySubresRange =
                    makeImageSubresourceRange(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u, 0u, 1u);
                const VkImageMemoryBarrier preCopyBarrier =
                    makeImageMemoryBarrier(VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                                           VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, *srcImage, preCopySubresRange);

                vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u,
                                      &preCopyBarrier);
            }
        }

        beginRenderPass(vk, *cmdBuffer, *renderPass, *framebuffer, makeRect2D(m_imageExtent2D), clearColor);
        {
            vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);

            vk.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipelineLayout, 0u, 1u,
                                     &descriptorSet.get(), 0u, nullptr);

            vk.cmdBindVertexBuffers(*cmdBuffer, 0u, 1u, &*vertexBuffer, &vertexBufferOffset);

            vk.cmdPushConstants(*cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0u, sizeof(sampleID),
                                &sampleID);

            vk.cmdDraw(*cmdBuffer, vertexCount, 1u, 0u, 0u);
        }
        endRenderPass(vk, *cmdBuffer);

        // Image copy
        {
            const VkImageMemoryBarrier preCopyBarrier =
                makeImageMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       *dstImage, dstSubresRange);
            const VkBufferImageCopy region =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u));
            const VkBufferMemoryBarrier postCopyBarrier = makeBufferMemoryBarrier(
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *dstBuffer, 0ull, VK_WHOLE_SIZE);

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &preCopyBarrier);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *dstImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *dstBuffer, 1u,
                                    &region);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                  nullptr, 1u, &postCopyBarrier, 0u, nullptr);
        }
    }
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);
}

bool ColorImagelessTestInstance::verifyBufferInternal(const void *resultData, const tcu::TextureFormat &textureFormat,
                                                      const tcu::TextureLevel &referenceImage, const std::string &name)
{
    const int dataSize(m_imageExtent2D.width * m_imageExtent2D.height * textureFormat.getPixelSize());
    const tcu::ConstPixelBufferAccess referenceAccess(referenceImage.getAccess());

    if (std::memcmp(resultData, referenceAccess.getDataPtr(), dataSize) != 0)
    {
        const tcu::ConstPixelBufferAccess resultImage(textureFormat, m_imageExtent2D.width, m_imageExtent2D.height, 1u,
                                                      resultData);
        bool ok;

        ok = tcu::intThresholdCompare(m_context.getTestContext().getLog(), name.c_str(), "", referenceAccess,
                                      resultImage, tcu::UVec4(1), tcu::COMPARE_LOG_RESULT);

        return ok;
    }

    return true;
}

bool ColorImagelessTestInstance::verifyBuffer(const UniquePtr<Allocation> &bufAlloc, const VkFormat bufferFormat,
                                              const std::string &name, const AspectFlags aspectFlags,
                                              const uint32_t sample, const uint32_t subpass)
{
    invalidateMappedMemoryRange(m_context.getDeviceInterface(), m_context.getDevice(), bufAlloc->getMemory(),
                                bufAlloc->getOffset(), VK_WHOLE_SIZE);

    const tcu::TextureFormat bufferTextureFormat(mapVkFormat(bufferFormat));
    const bool multisampled(sample != NO_SAMPLE);
    const bool depth((aspectFlags & ASPECT_DEPTH) != 0);
    const bool stencil((aspectFlags & ASPECT_STENCIL) != 0);
    const bool convertRequired((depth || stencil) && !multisampled);
    const tcu::TextureFormat convertTextureFormat(
        tcu::TextureFormat(tcu::TextureFormat::R, tcu::TextureFormat::UNORM_INT8));
    const tcu::TextureFormat referenceTextureFormat(convertRequired ? convertTextureFormat : bufferTextureFormat);
    const MovePtr<tcu::TextureLevel> referenceImage(
        generateReferenceImage(referenceTextureFormat, aspectFlags, sample, subpass));

    if (!multisampled && depth)
    {
        MovePtr<tcu::TextureLevel> convertedImage(convertDepthToColor(bufferTextureFormat, m_imageExtent2D.width,
                                                                      m_imageExtent2D.height, bufAlloc->getHostPtr(),
                                                                      convertTextureFormat));
        tcu::ConstPixelBufferAccess convertedAccess(convertedImage->getAccess());

        return verifyBufferInternal(convertedAccess.getDataPtr(), convertTextureFormat, *referenceImage, name);
    }
    else if (!multisampled && stencil)
    {
        MovePtr<tcu::TextureLevel> convertedImage(convertStencilToColor(bufferTextureFormat, m_imageExtent2D.width,
                                                                        m_imageExtent2D.height, bufAlloc->getHostPtr(),
                                                                        convertTextureFormat));
        tcu::ConstPixelBufferAccess convertedAccess(convertedImage->getAccess());

        return verifyBufferInternal(convertedAccess.getDataPtr(), convertTextureFormat, *referenceImage, name);
    }
    else
    {
        const void *resultData(bufAlloc->getHostPtr());

        return verifyBufferInternal(resultData, bufferTextureFormat, *referenceImage, name);
    }
}

MovePtr<tcu::TextureLevel> ColorImagelessTestInstance::generateReferenceImage(const tcu::TextureFormat &textureFormat,
                                                                              const AspectFlags aspectFlags,
                                                                              const uint32_t sample,
                                                                              const uint32_t subpass)
{
    const int width  = m_imageExtent2D.width;
    const int height = m_imageExtent2D.height;
    const int componentValue(static_cast<int>(0.75f * 0x100));
    const tcu::RGBA colorDrawRGBA(tcu::RGBA(componentValue, componentValue, componentValue, 0xFF));
    const tcu::Vec4 colorDraw(colorDrawRGBA.toVec());
    const tcu::Vec4 colorFill(tcu::RGBA::black().toVec());
    MovePtr<tcu::TextureLevel> image(new tcu::TextureLevel(textureFormat, width, height));
    tcu::PixelBufferAccess access(image->getAccess());

    DE_UNREF(aspectFlags);
    DE_ASSERT(aspectFlags == ASPECT_COLOR);
    DE_UNREF(sample);
    DE_ASSERT(sample == NO_SAMPLE);
    DE_UNREF(subpass);
    DE_ASSERT(subpass == NO_SUBPASS);

    for (int y = 0; y < height; ++y)
    {
        const tcu::Vec4 &validColor = (y < height / 2) ? colorFill : colorDraw;

        for (int x = 0; x < width; ++x)
            access.setPixel(validColor, x, y);
    }

    return image;
}

std::vector<float> ColorImagelessTestInstance::getVertices(void)
{
    return {
        -1.0f, 0.0f,  0.0f, 1.0f, -1.0f, +1.0f, 0.0f, 1.0f, +1.0f, 0.0f,  0.0f, 1.0f,
        -1.0f, +1.0f, 0.0f, 1.0f, +1.0f, 0.0f,  0.0f, 1.0f, +1.0f, +1.0f, 0.0f, 1.0f,
    };
}

tcu::TestStatus ColorImagelessTestInstance::iterate(void)
{
    const DeviceInterface &vk       = m_context.getDeviceInterface();
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue             = m_context.getUniversalQueue();
    Allocator &allocator            = m_context.getDefaultAllocator();

    const tcu::Vec4 clearColor = tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    const VkFormat colorFormat = m_parameters.colorFormat;
    const VkDeviceSize colorBufferSize =
        m_imageExtent2D.width * m_imageExtent2D.height * tcu::getPixelSize(mapVkFormat(colorFormat));
    const VkImageSubresourceRange colorSubresRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);

    const Unique<VkImage> colorImage(
        makeImage(vk, device, makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage)));
    const UniquePtr<Allocation> colorImageAlloc(bindImage(vk, device, allocator, *colorImage, MemoryRequirement::Any));
    const Unique<VkImageView> colorAttachment(
        makeImageView(vk, device, *colorImage, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorSubresRange));
    const Unique<VkBuffer> colorBuffer(makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    const UniquePtr<Allocation> colorBufferAlloc(
        bindBuffer(vk, device, allocator, *colorBuffer, MemoryRequirement::HostVisible));

    const Unique<VkShaderModule> vertModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("vert"), 0u));
    const Unique<VkShaderModule> fragModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("frag"), 0u));
    const Unique<VkRenderPass> renderPass(makeRenderPass(vk, device, colorFormat, m_parameters.dsFormat));
    const Unique<VkFramebuffer> framebuffer(makeFramebuffer(vk, device, *renderPass, m_imageExtent2D, &colorFormat,
                                                            m_colorImageUsage, &m_parameters.dsFormat,
                                                            m_parameters.extendedFlags));
    const Unique<VkPipelineLayout> pipelineLayout(makePipelineLayout(vk, device));
    const Unique<VkPipeline> pipeline(
        makeGraphicsPipeline(vk, device, *pipelineLayout, *renderPass, *vertModule, *fragModule, m_imageExtent2D));
    const Unique<VkCommandPool> cmdPool(
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    const std::vector<float> vertexArray(getVertices());
    const uint32_t vertexCount(static_cast<uint32_t>(vertexArray.size() / 4u));
    const VkDeviceSize vertexArraySize(vertexArray.size() * sizeof(vertexArray[0]));
    const Unique<VkBuffer> vertexBuffer(makeBuffer(vk, device, vertexArraySize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));
    const UniquePtr<Allocation> vertexBufferAlloc(
        bindBuffer(vk, device, allocator, *vertexBuffer, MemoryRequirement::HostVisible));
    const VkDeviceSize vertexBufferOffset(0u);

    fillBuffer(vk, device, *vertexBufferAlloc, &vertexArray[0], vertexArraySize);

    beginCommandBuffer(vk, *cmdBuffer);
    {
        const VkRenderPassAttachmentBeginInfo renderPassAttachmentBeginInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO, //  VkStructureType sType;
            nullptr,                                             //  const void* pNext;
            1u,                                                  //  uint32_t attachmentCount;
            &*colorAttachment                                    //  const VkImageView* pAttachments;
        };

        beginRenderPass(vk, *cmdBuffer, *renderPass, *framebuffer, makeRect2D(m_imageExtent2D), clearColor,
                        &renderPassAttachmentBeginInfo);
        {
            vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);

            vk.cmdBindVertexBuffers(*cmdBuffer, 0u, 1u, &*vertexBuffer, &vertexBufferOffset);

            vk.cmdDraw(*cmdBuffer, vertexCount, 1u, 0u, 0u);
        }
        endRenderPass(vk, *cmdBuffer);

        // Color image copy
        {
            const VkImageMemoryBarrier preCopyBarrier =
                makeImageMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       *colorImage, colorSubresRange);
            const VkBufferImageCopy region =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u));
            const VkBufferMemoryBarrier postCopyBarrier = makeBufferMemoryBarrier(
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *colorBuffer, 0ull, VK_WHOLE_SIZE);

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &preCopyBarrier);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *colorImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *colorBuffer, 1u,
                                    &region);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                  nullptr, 1u, &postCopyBarrier, 0u, nullptr);
        }
    }
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    if (verifyBuffer(colorBufferAlloc, colorFormat, "Color", ASPECT_COLOR))
        return tcu::TestStatus::pass("Pass");
    else
        return tcu::TestStatus::fail("Fail");
}

class DepthImagelessTestInstance : public ColorImagelessTestInstance
{
public:
    DepthImagelessTestInstance(Context &context, const TestParameters &parameters);

protected:
    virtual tcu::TestStatus iterate(void);

    virtual std::vector<float> getVertices(void);

    virtual MovePtr<tcu::TextureLevel> generateReferenceImage(const tcu::TextureFormat &textureFormat,
                                                              const AspectFlags aspectFlags, const uint32_t sample,
                                                              const uint32_t subpass);

    VkImageUsageFlags m_dsImageUsage;
};

DepthImagelessTestInstance::DepthImagelessTestInstance(Context &context, const TestParameters &parameters)
    : ColorImagelessTestInstance(context, parameters)
    , m_dsImageUsage(VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
{
}

MovePtr<tcu::TextureLevel> DepthImagelessTestInstance::generateReferenceImage(const tcu::TextureFormat &textureFormat,
                                                                              const AspectFlags aspectFlags,
                                                                              const uint32_t sample,
                                                                              const uint32_t subpass)
{
    const bool color   = ((aspectFlags & ASPECT_COLOR) != 0);
    const bool depth   = ((aspectFlags & ASPECT_DEPTH) != 0);
    const bool stencil = ((aspectFlags & ASPECT_STENCIL) != 0);
    const int width    = m_imageExtent2D.width;
    const int height   = m_imageExtent2D.height;
    MovePtr<tcu::TextureLevel> image(new tcu::TextureLevel(textureFormat, width, height));
    tcu::PixelBufferAccess access(image->getAccess());

    DE_ASSERT(dePop32(aspectFlags) == 1);
    DE_UNREF(sample);
    DE_ASSERT(sample == NO_SAMPLE);
    DE_UNREF(subpass);
    DE_ASSERT(subpass == NO_SUBPASS);

    if (color)
    {
        const int componentValue(static_cast<int>(0.75f * 0x100));
        const tcu::RGBA colorDrawRGBA(tcu::RGBA(componentValue, componentValue, componentValue, 0xFF));
        const tcu::Vec4 colorDraw(colorDrawRGBA.toVec());
        const tcu::Vec4 colorDrawTop(tcu::RGBA::white().toVec());
        const tcu::Vec4 colorFill(tcu::RGBA::black().toVec());

        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
            {
                const tcu::Vec4 &validColor = (y < height / 2) ? colorFill : (x < width / 2) ? colorDraw : colorDrawTop;

                access.setPixel(validColor, x, y);
            }
    }

    if (depth)
    {
        const int colorFillValue(static_cast<int>(1.00f * 0x100));
        const int colorDrawValue(static_cast<int>(0.50f * 0x100));
        const int colorTopValue(static_cast<int>(0.25f * 0x100));
        const tcu::IVec4 colorFill(colorFillValue, 0, 0, 0xFF);
        const tcu::IVec4 colorDraw(colorDrawValue, 0, 0, 0xFF);
        const tcu::IVec4 colorTop(colorTopValue, 0, 0, 0xFF);

        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
            {
                const tcu::IVec4 &validColor = (y < height / 2) ? colorFill : (x < width / 2) ? colorDraw : colorTop;

                access.setPixel(validColor, x, y);
            }
    }

    if (stencil)
    {
        const int colorFillValue(static_cast<int>(0.00f * 0x100));
        const int colorDrawValue(static_cast<int>(0.25f * 0x100));
        const int colorTopValue(static_cast<int>(0.50f * 0x100));
        const tcu::IVec4 colorFill(colorFillValue, 0, 0, 0xFF);
        const tcu::IVec4 colorDraw(colorDrawValue, 0, 0, 0xFF);
        const tcu::IVec4 colorTop(colorTopValue, 0, 0, 0xFF);

        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
            {
                const tcu::IVec4 &validColor = (y < height / 2) ? colorFill : (x < width / 2) ? colorDraw : colorTop;

                access.setPixel(validColor, x, y);
            }
    }

    return image;
}

std::vector<float> DepthImagelessTestInstance::getVertices(void)
{
    return {
        -1.0f, 0.0f,  0.50f, 1.0f, -1.0f, +1.0f, 0.50f, 1.0f, +1.0f, 0.0f,  0.50f, 1.0f,
        -1.0f, +1.0f, 0.50f, 1.0f, +1.0f, 0.0f,  0.50f, 1.0f, +1.0f, +1.0f, 0.50f, 1.0f,

        0.0f,  0.0f,  0.25f, 1.0f, 0.0f,  +1.0f, 0.25f, 1.0f, +1.0f, 0.0f,  0.25f, 1.0f,
        0.0f,  +1.0f, 0.25f, 1.0f, +1.0f, 0.0f,  0.25f, 1.0f, +1.0f, +1.0f, 0.25f, 1.0f,
    };
}

tcu::TestStatus DepthImagelessTestInstance::iterate(void)
{
    const DeviceInterface &vk       = m_context.getDeviceInterface();
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue             = m_context.getUniversalQueue();
    Allocator &allocator            = m_context.getDefaultAllocator();

    const uint32_t sampleCount                  = 1u;
    const VkSampleCountFlagBits sampleCountFlag = sampleCountBitFromSampleCount(sampleCount);
    const tcu::Vec4 clearColor                  = tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    const VkFormat colorFormat                  = m_parameters.colorFormat;
    const VkDeviceSize colorBufferSize =
        m_imageExtent2D.width * m_imageExtent2D.height * tcu::getPixelSize(mapVkFormat(colorFormat));
    const VkImageSubresourceRange colorSubresRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);

    const Unique<VkImage> colorImage(
        makeImage(vk, device, makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage)));
    const UniquePtr<Allocation> colorImageAlloc(bindImage(vk, device, allocator, *colorImage, MemoryRequirement::Any));
    const Unique<VkImageView> colorAttachment(
        makeImageView(vk, device, *colorImage, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorSubresRange));
    const Unique<VkBuffer> colorBuffer(makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    const UniquePtr<Allocation> colorBufferAlloc(
        bindBuffer(vk, device, allocator, *colorBuffer, MemoryRequirement::HostVisible));

    const float clearDepth                      = 1.0f;
    const uint32_t clearStencil                 = 0u;
    const VkFormat dsFormat                     = m_parameters.dsFormat;
    const uint32_t dsImagePixelSize             = static_cast<uint32_t>(tcu::getPixelSize(mapVkFormat(dsFormat)));
    const VkImageAspectFlags dsAspectFlags      = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    const VkImageSubresourceRange dsSubresRange = makeImageSubresourceRange(dsAspectFlags, 0u, 1u, 0u, 1u);

    const VkDeviceSize depthBufferSize   = m_imageExtent2D.width * m_imageExtent2D.height * dsImagePixelSize;
    const VkFormat stencilBufferFormat   = getStencilBufferFormat(dsFormat);
    const uint32_t stencilPixelSize      = static_cast<uint32_t>(tcu::getPixelSize(mapVkFormat(stencilBufferFormat)));
    const VkDeviceSize stencilBufferSize = m_imageExtent2D.width * m_imageExtent2D.height * stencilPixelSize;

    const Unique<VkImage> dsImage(
        makeImage(vk, device, makeImageCreateInfo(dsFormat, m_imageExtent2D, m_dsImageUsage)));
    const UniquePtr<Allocation> dsImageAlloc(bindImage(vk, device, allocator, *dsImage, MemoryRequirement::Any));
    const Unique<VkImageView> dsAttachment(
        makeImageView(vk, device, *dsImage, VK_IMAGE_VIEW_TYPE_2D, dsFormat, dsSubresRange));
    const Unique<VkBuffer> depthBuffer(
        makeBuffer(vk, device, depthBufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    const UniquePtr<Allocation> depthBufferAlloc(
        bindBuffer(vk, device, allocator, *depthBuffer, MemoryRequirement::HostVisible));
    const Unique<VkBuffer> stencilBuffer(
        makeBuffer(vk, device, stencilBufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    const UniquePtr<Allocation> stencilBufferAlloc(
        bindBuffer(vk, device, allocator, *stencilBuffer, MemoryRequirement::HostVisible));

    const Unique<VkShaderModule> vertModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("vert"), 0u));
    const Unique<VkShaderModule> fragModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("frag"), 0u));
    const Unique<VkRenderPass> renderPass(makeRenderPass(vk, device, colorFormat, dsFormat, sampleCountFlag));
    const Unique<VkFramebuffer> framebuffer(makeFramebuffer(vk, device, *renderPass, m_imageExtent2D, &colorFormat,
                                                            m_colorImageUsage, &dsFormat, m_parameters.extendedFlags,
                                                            m_dsImageUsage));
    const Unique<VkPipelineLayout> pipelineLayout(makePipelineLayout(vk, device));
    const Unique<VkPipeline> pipeline(makeGraphicsPipeline(vk, device, *pipelineLayout, *renderPass, *vertModule,
                                                           *fragModule, m_imageExtent2D, ASPECT_DEPTH_STENCIL));
    const Unique<VkCommandPool> cmdPool(
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    const std::vector<float> vertexArray(getVertices());
    const uint32_t vertexCount(static_cast<uint32_t>(vertexArray.size() / 4u));
    const VkDeviceSize vertexArraySize(vertexArray.size() * sizeof(vertexArray[0]));
    const Unique<VkBuffer> vertexBuffer(makeBuffer(vk, device, vertexArraySize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));
    const UniquePtr<Allocation> vertexBufferAlloc(
        bindBuffer(vk, device, allocator, *vertexBuffer, MemoryRequirement::HostVisible));
    const VkDeviceSize vertexBufferOffset(0u);

    fillBuffer(vk, device, *vertexBufferAlloc, &vertexArray[0], vertexArraySize);

    beginCommandBuffer(vk, *cmdBuffer);
    {
        const VkImageView attachments[]                                     = {*colorAttachment, *dsAttachment};
        const VkRenderPassAttachmentBeginInfo renderPassAttachmentBeginInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO, //  VkStructureType sType;
            nullptr,                                             //  const void* pNext;
            DE_LENGTH_OF_ARRAY(attachments),                     //  uint32_t attachmentCount;
            attachments                                          //  const VkImageView* pAttachments;
        };

        beginRenderPass(vk, *cmdBuffer, *renderPass, *framebuffer, makeRect2D(m_imageExtent2D), clearColor, clearDepth,
                        clearStencil, &renderPassAttachmentBeginInfo);
        {
            vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);

            vk.cmdBindVertexBuffers(*cmdBuffer, 0u, 1u, &*vertexBuffer, &vertexBufferOffset);

            vk.cmdDraw(*cmdBuffer, vertexCount, 1u, 0u, 0u);
        }
        endRenderPass(vk, *cmdBuffer);

        // Color image copy
        {
            const VkImageMemoryBarrier preCopyBarrier =
                makeImageMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       *colorImage, colorSubresRange);
            const VkBufferImageCopy region =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u));
            const VkBufferMemoryBarrier postCopyBarrier = makeBufferMemoryBarrier(
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *colorBuffer, 0ull, VK_WHOLE_SIZE);

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &preCopyBarrier);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *colorImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *colorBuffer, 1u,
                                    &region);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                  nullptr, 1u, &postCopyBarrier, 0u, nullptr);
        }

        // Depth/Stencil image copy
        {
            const VkImageMemoryBarrier preCopyBarrier =
                makeImageMemoryBarrier(VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                                       VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *dsImage, dsSubresRange);
            const VkBufferImageCopy depthCopyRegion =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 0u, 1u));
            const VkBufferImageCopy stencilCopyRegion =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 0u, 1u));
            const VkBufferMemoryBarrier postCopyBarriers[] = {
                makeBufferMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *depthBuffer, 0ull,
                                        VK_WHOLE_SIZE),
                makeBufferMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *stencilBuffer, 0ull,
                                        VK_WHOLE_SIZE),
            };

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  0u, 0u, nullptr, 0u, nullptr, 1u, &preCopyBarrier);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *dsImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *depthBuffer, 1u,
                                    &depthCopyRegion);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *dsImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *stencilBuffer, 1u,
                                    &stencilCopyRegion);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                  nullptr, DE_LENGTH_OF_ARRAY(postCopyBarriers), postCopyBarriers, 0u, nullptr);
        }
    }
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    {
        std::string result;

        if (!verifyBuffer(colorBufferAlloc, colorFormat, "Color", ASPECT_COLOR))
            result += " Color";

        if (!verifyBuffer(depthBufferAlloc, dsFormat, "Depth", ASPECT_DEPTH))
            result += " Depth";

        if (!verifyBuffer(stencilBufferAlloc, stencilBufferFormat, "Stencil", ASPECT_STENCIL))
            result += " Stencil";

        if (result.empty())
            return tcu::TestStatus::pass("Pass");
        else
            return tcu::TestStatus::fail("Following parts of image are incorrect:" + result);
    }
}

class ColorResolveImagelessTestInstance : public ColorImagelessTestInstance
{
public:
    ColorResolveImagelessTestInstance(Context &context, const TestParameters &parameters);

protected:
    virtual tcu::TestStatus iterate(void);

    virtual MovePtr<tcu::TextureLevel> generateReferenceImage(const tcu::TextureFormat &textureFormat,
                                                              const AspectFlags aspectFlags, const uint32_t sample,
                                                              const uint32_t subpass);

    virtual std::vector<float> getVertices(void);
};

ColorResolveImagelessTestInstance::ColorResolveImagelessTestInstance(Context &context, const TestParameters &parameters)
    : ColorImagelessTestInstance(context, parameters)
{
    // To validate per-sample image image must also be sampled
    m_colorImageUsage |= VK_IMAGE_USAGE_SAMPLED_BIT;
}

MovePtr<tcu::TextureLevel> ColorResolveImagelessTestInstance::generateReferenceImage(
    const tcu::TextureFormat &textureFormat, const AspectFlags aspectFlags, const uint32_t sample,
    const uint32_t subpass)
{
    const int width  = m_imageExtent2D.width;
    const int height = m_imageExtent2D.height;
    MovePtr<tcu::TextureLevel> image(new tcu::TextureLevel(textureFormat, width, height));
    tcu::PixelBufferAccess access(image->getAccess());
    const int componentValue(static_cast<int>(0.75f * 0x100));
    const tcu::RGBA colorDrawRGBA(tcu::RGBA(componentValue, componentValue, componentValue, 0xFF));
    const tcu::Vec4 colorDraw(colorDrawRGBA.toVec());
    const tcu::Vec4 colorFill(tcu::RGBA::black().toVec());
    const tcu::Vec4 colorEdge0(colorDraw);
    const tcu::Vec4 colorEdge1(colorFill);
    const tcu::Vec4 colorEdge2(colorDraw);
    const tcu::Vec4 colorEdge3(colorFill);
    const tcu::Vec4 colorEdgeR((colorDraw.x() + colorFill.x()) / 2, (colorDraw.y() + colorFill.y()) / 2,
                               (colorDraw.z() + colorFill.z()) / 2, colorDraw.w()); // AVERAGE
    const tcu::Vec4 &colorEdge = sample == 0 ? colorEdge0 :
                                 sample == 1 ? colorEdge1 :
                                 sample == 2 ? colorEdge2 :
                                 sample == 3 ? colorEdge3 :
                                               colorEdgeR;

    DE_UNREF(aspectFlags);
    DE_ASSERT(dePop32(aspectFlags) == 1);
    DE_ASSERT(aspectFlags == ASPECT_COLOR);
    DE_UNREF(subpass);
    DE_ASSERT(subpass == NO_SUBPASS);

    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            const int mx                = width - 1 - x;
            const tcu::Vec4 &validColor = (y == mx) ? colorEdge : (y > mx) ? colorFill : colorDraw;

            access.setPixel(validColor, x, y);
        }

    return image;
}

std::vector<float> ColorResolveImagelessTestInstance::getVertices(void)
{
    return {
        -1.0f, -1.0f, 0.0f, 1.0f, -1.0f, +1.0f, 0.0f, 1.0f, +1.0f, -1.0f, 0.0f, 1.0f,
    };
}

tcu::TestStatus ColorResolveImagelessTestInstance::iterate(void)
{
    const DeviceInterface &vk       = m_context.getDeviceInterface();
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue             = m_context.getUniversalQueue();
    Allocator &allocator            = m_context.getDefaultAllocator();

    const VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_4_BIT;
    const tcu::Vec4 clearColor              = tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    const VkFormat colorFormat              = m_parameters.colorFormat;
    const VkDeviceSize colorBufferSize =
        m_imageExtent2D.width * m_imageExtent2D.height * tcu::getPixelSize(mapVkFormat(colorFormat));
    const VkImageSubresourceRange colorSubresRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);

    const Unique<VkImage> colorImage(
        makeImage(vk, device, makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage, sampleCount)));
    const UniquePtr<Allocation> colorImageAlloc(bindImage(vk, device, allocator, *colorImage, MemoryRequirement::Any));
    const Unique<VkImageView> colorAttachment(
        makeImageView(vk, device, *colorImage, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorSubresRange));

    const Unique<VkImage> colorResolveImage(
        makeImage(vk, device, makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage)));
    const UniquePtr<Allocation> colorResolveImageAlloc(
        bindImage(vk, device, allocator, *colorResolveImage, MemoryRequirement::Any));
    const Unique<VkImageView> colorResolveAttachment(
        makeImageView(vk, device, *colorResolveImage, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorSubresRange));
    const Unique<VkBuffer> colorResolveBuffer(
        makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    const UniquePtr<Allocation> colorResolveBufferAlloc(
        bindBuffer(vk, device, allocator, *colorResolveBuffer, MemoryRequirement::HostVisible));

    const Unique<VkShaderModule> vertModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("vert"), 0u));
    const Unique<VkShaderModule> fragModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("frag"), 0u));
    const Unique<VkRenderPass> renderPass(makeRenderPass(vk, device, colorFormat, m_parameters.dsFormat, sampleCount));
    const Unique<VkFramebuffer> framebuffer(makeFramebuffer(vk, device, *renderPass, m_imageExtent2D, &colorFormat,
                                                            m_colorImageUsage, &m_parameters.dsFormat,
                                                            m_parameters.extendedFlags, 0u, ASPECT_COLOR));
    const Unique<VkPipelineLayout> pipelineLayout(makePipelineLayout(vk, device));
    const Unique<VkPipeline> pipeline(makeGraphicsPipeline(vk, device, *pipelineLayout, *renderPass, *vertModule,
                                                           *fragModule, m_imageExtent2D, ASPECT_NONE, sampleCount));
    const Unique<VkCommandPool> cmdPool(
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    const std::vector<float> vertexArray(getVertices());
    const uint32_t vertexCount(static_cast<uint32_t>(vertexArray.size() / 4u));
    const VkDeviceSize vertexArraySize(vertexArray.size() * sizeof(vertexArray[0]));
    const Unique<VkBuffer> vertexBuffer(makeBuffer(vk, device, vertexArraySize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));
    const UniquePtr<Allocation> vertexBufferAlloc(
        bindBuffer(vk, device, allocator, *vertexBuffer, MemoryRequirement::HostVisible));
    const VkDeviceSize vertexBufferOffset(0u);

    fillBuffer(vk, device, *vertexBufferAlloc, &vertexArray[0], vertexArraySize);

    beginCommandBuffer(vk, *cmdBuffer);
    {
        const VkImageView attachments[] = {*colorAttachment, *colorResolveAttachment};
        const VkRenderPassAttachmentBeginInfo renderPassAttachmentBeginInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO, //  VkStructureType sType;
            nullptr,                                             //  const void* pNext;
            DE_LENGTH_OF_ARRAY(attachments),                     //  uint32_t attachmentCount;
            attachments                                          //  const VkImageView* pAttachments;
        };

        beginRenderPass(vk, *cmdBuffer, *renderPass, *framebuffer, makeRect2D(m_imageExtent2D), clearColor,
                        &renderPassAttachmentBeginInfo);
        {
            vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);

            vk.cmdBindVertexBuffers(*cmdBuffer, 0u, 1u, &*vertexBuffer, &vertexBufferOffset);

            vk.cmdDraw(*cmdBuffer, vertexCount, 1u, 0u, 0u);
        }
        endRenderPass(vk, *cmdBuffer);

        // Color image copy
        {
            const VkImageMemoryBarrier preCopyBarrier =
                makeImageMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       *colorResolveImage, colorSubresRange);
            const VkBufferImageCopy region =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u));
            const VkBufferMemoryBarrier postCopyBarrier = makeBufferMemoryBarrier(
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *colorResolveBuffer, 0ull, VK_WHOLE_SIZE);

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &preCopyBarrier);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *colorResolveImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    *colorResolveBuffer, 1u, &region);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                  nullptr, 1u, &postCopyBarrier, 0u, nullptr);
        }
    }
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    {
        std::string result;

        if (!verifyBuffer(colorResolveBufferAlloc, colorFormat, "ResolveColor", ASPECT_COLOR))
            result += " ResolveColor";

        // Parse color aspect of separate samples of multisample image
        for (uint32_t sampleNdx = 0; sampleNdx < sampleCount; ++sampleNdx)
        {
            const std::string name("Color" + de::toString(sampleNdx));
            const Unique<VkImage> imageSample(
                makeImage(vk, device, makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage)));
            const UniquePtr<Allocation> imageSampleAlloc(
                bindImage(vk, device, allocator, *imageSample, MemoryRequirement::Any));
            const Unique<VkBuffer> imageBuffer(
                makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
            const UniquePtr<Allocation> imageBufferAlloc(
                bindBuffer(vk, device, allocator, *imageBuffer, MemoryRequirement::HostVisible));

            readOneSampleFromMultisampleImage(colorFormat, colorImage, sampleNdx, colorFormat, imageSample, imageBuffer,
                                              ASPECT_COLOR);

            if (!verifyBuffer(imageBufferAlloc, colorFormat, name, ASPECT_COLOR, sampleNdx))
                result += " " + name;
        }

        if (result.empty())
            return tcu::TestStatus::pass("Pass");
        else
            return tcu::TestStatus::fail("Fail");
    }
}

#ifndef CTS_USES_VULKANSC
class MultisampledRenderToSingleSampledTestInstance : public ColorResolveImagelessTestInstance
{
public:
    MultisampledRenderToSingleSampledTestInstance(Context &context, const TestParameters &parameters);

protected:
    virtual tcu::TestStatus iterate(void);
};

MultisampledRenderToSingleSampledTestInstance::MultisampledRenderToSingleSampledTestInstance(
    Context &context, const TestParameters &parameters)
    : ColorResolveImagelessTestInstance(context, parameters)
{
}

tcu::TestStatus MultisampledRenderToSingleSampledTestInstance::iterate(void)
{
    const DeviceInterface &vk       = m_context.getDeviceInterface();
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue             = m_context.getUniversalQueue();
    Allocator &allocator            = m_context.getDefaultAllocator();

    const VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_4_BIT;
    const VkImageCreateFlags colorFlags     = VK_IMAGE_CREATE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED_BIT_EXT;
    const tcu::Vec4 clearColor              = tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    const VkFormat colorFormat              = m_parameters.colorFormat;
    const VkDeviceSize colorBufferSize =
        m_imageExtent2D.width * m_imageExtent2D.height * tcu::getPixelSize(mapVkFormat(colorFormat));
    const VkImageSubresourceRange colorSubresRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);

    VkImageCreateInfo colorImageCreateInfo = makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage);
    colorImageCreateInfo.flags             = colorFlags;

    const Unique<VkImage> colorImage(makeImage(vk, device, colorImageCreateInfo));
    const UniquePtr<Allocation> colorImageAlloc(bindImage(vk, device, allocator, *colorImage, MemoryRequirement::Any));
    const Unique<VkImageView> colorAttachment(
        makeImageView(vk, device, *colorImage, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorSubresRange));
    const Unique<VkBuffer> colorBuffer(makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    const UniquePtr<Allocation> colorBufferAlloc(
        bindBuffer(vk, device, allocator, *colorBuffer, MemoryRequirement::HostVisible));

    const Unique<VkShaderModule> vertModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("vert")));
    const Unique<VkShaderModule> fragModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("frag")));
    const Unique<VkRenderPass> renderPass(
        makeMultisampledRenderToSingleSampledRenderPass(vk, device, colorFormat, sampleCount));
    const Unique<VkFramebuffer> framebuffer(
        makeFramebuffer(vk, device, *renderPass, m_imageExtent2D, &colorFormat, m_colorImageUsage,
                        &m_parameters.dsFormat, m_parameters.extendedFlags, 0u, ASPECT_NONE, 0u, colorFlags));
    const Unique<VkPipelineLayout> pipelineLayout(makePipelineLayout(vk, device));
    const Unique<VkPipeline> pipeline(makeGraphicsPipeline(vk, device, *pipelineLayout, *renderPass, *vertModule,
                                                           *fragModule, m_imageExtent2D, ASPECT_NONE, sampleCount));
    const Unique<VkCommandPool> cmdPool(
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    const std::vector<float> vertexArray(getVertices());
    const uint32_t vertexCount(static_cast<uint32_t>(vertexArray.size() / 4u));
    const VkDeviceSize vertexArraySize(vertexArray.size() * sizeof(vertexArray[0]));
    const Unique<VkBuffer> vertexBuffer(makeBuffer(vk, device, vertexArraySize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));
    const UniquePtr<Allocation> vertexBufferAlloc(
        bindBuffer(vk, device, allocator, *vertexBuffer, MemoryRequirement::HostVisible));
    const VkDeviceSize vertexBufferOffset(0u);

    fillBuffer(vk, device, *vertexBufferAlloc, &vertexArray[0], vertexArraySize);

    beginCommandBuffer(vk, *cmdBuffer);
    {
        VkRenderPassAttachmentBeginInfo renderPassAttachmentBeginInfo = initVulkanStructure();
        renderPassAttachmentBeginInfo.attachmentCount                 = 1u;
        renderPassAttachmentBeginInfo.pAttachments                    = &*colorAttachment;

        beginRenderPass(vk, *cmdBuffer, *renderPass, *framebuffer, makeRect2D(m_imageExtent2D), clearColor,
                        &renderPassAttachmentBeginInfo);
        {
            vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);

            vk.cmdBindVertexBuffers(*cmdBuffer, 0u, 1u, &*vertexBuffer, &vertexBufferOffset);

            vk.cmdDraw(*cmdBuffer, vertexCount, 1u, 0u, 0u);
        }
        endRenderPass(vk, *cmdBuffer);

        {
            const VkImageMemoryBarrier preCopyBarrier =
                makeImageMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       *colorImage, colorSubresRange);
            const VkBufferImageCopy region =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u));
            const VkBufferMemoryBarrier postCopyBarrier = makeBufferMemoryBarrier(
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *colorBuffer, 0ull, VK_WHOLE_SIZE);

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &preCopyBarrier);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *colorImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *colorBuffer, 1u,
                                    &region);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                  nullptr, 1u, &postCopyBarrier, 0u, nullptr);
        }
    }
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    if (!verifyBuffer(colorBufferAlloc, colorFormat, "Color", ASPECT_COLOR))
    {
        return tcu::TestStatus::fail("Fail");
    }
    return tcu::TestStatus::pass("Pass");
}
#endif // CTS_USES_VULKANSC

class DepthResolveImagelessTestInstance : public DepthImagelessTestInstance
{
public:
    DepthResolveImagelessTestInstance(Context &context, const TestParameters &parameters);

protected:
    virtual tcu::TestStatus iterate(void);

    virtual MovePtr<tcu::TextureLevel> generateReferenceImage(const tcu::TextureFormat &textureFormat,
                                                              const AspectFlags aspectFlags, const uint32_t sample,
                                                              const uint32_t subpass);

    virtual std::vector<float> getVertices(void);
};

DepthResolveImagelessTestInstance::DepthResolveImagelessTestInstance(Context &context, const TestParameters &parameters)
    : DepthImagelessTestInstance(context, parameters)
{
    m_colorImageUsage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    m_dsImageUsage |= VK_IMAGE_USAGE_SAMPLED_BIT;
}

MovePtr<tcu::TextureLevel> DepthResolveImagelessTestInstance::generateReferenceImage(
    const tcu::TextureFormat &textureFormat, const AspectFlags aspectFlags, const uint32_t sample,
    const uint32_t subpass)
{
    const bool color   = ((aspectFlags & ASPECT_COLOR) != 0);
    const bool depth   = ((aspectFlags & ASPECT_DEPTH) != 0);
    const bool stencil = ((aspectFlags & ASPECT_STENCIL) != 0);
    const int width    = m_imageExtent2D.width;
    const int height   = m_imageExtent2D.height;
    MovePtr<tcu::TextureLevel> image(new tcu::TextureLevel(textureFormat, width, height));
    tcu::PixelBufferAccess access(image->getAccess());

    DE_ASSERT(dePop32(aspectFlags) == 1);
    DE_UNREF(subpass);

    if (color)
    {
        const tcu::Vec4 colorDraw(tcu::RGBA::blue().toVec());
        const tcu::Vec4 colorFill(tcu::RGBA::black().toVec());
        const tcu::Vec4 colorEdge0(colorDraw);
        const tcu::Vec4 colorEdge1(colorFill);
        const tcu::Vec4 colorEdge2(colorDraw);
        const tcu::Vec4 colorEdge3(colorFill);
        const tcu::Vec4 colorEdgeR((colorDraw.x() + colorFill.x()) / 2, (colorDraw.y() + colorFill.y()) / 2,
                                   (colorDraw.z() + colorFill.z()) / 2, colorDraw.w()); // AVERAGE
        const tcu::Vec4 &colorEdge = sample == 0 ? colorEdge0 :
                                     sample == 1 ? colorEdge1 :
                                     sample == 2 ? colorEdge2 :
                                     sample == 3 ? colorEdge3 :
                                                   colorEdgeR;

        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
            {
                const int mx                = width - 1 - x;
                const tcu::Vec4 &validColor = (y == mx) ? colorEdge : (y > mx) ? colorFill : colorDraw;

                access.setPixel(validColor, x, y);
            }
    }

    if (depth)
    {
        const int colorFillValue(static_cast<int>(1.00f * 0x100));
        const int colorDrawValue(static_cast<int>(0.00f * 0x100));
        const tcu::IVec4 colorFill(colorFillValue, colorFillValue, colorFillValue, 0xFF);
        const tcu::IVec4 colorDraw(colorDrawValue, colorDrawValue, colorDrawValue, 0xFF);
        const tcu::IVec4 colorEdge0(colorDraw);
        const tcu::IVec4 colorEdge1(colorFill);
        const tcu::IVec4 colorEdge2(colorDraw);
        const tcu::IVec4 colorEdge3(colorFill);
        const tcu::IVec4 colorEdgeR(colorEdge0); // SAMPLE_ZERO
        const tcu::IVec4 &colorEdge = sample == 0 ? colorEdge0 :
                                      sample == 1 ? colorEdge1 :
                                      sample == 2 ? colorEdge2 :
                                      sample == 3 ? colorEdge3 :
                                                    colorEdgeR;

        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
            {
                const int mx                 = width - 1 - x;
                const tcu::IVec4 &validColor = (y == mx) ? colorEdge : (y > mx) ? colorFill : colorDraw;

                access.setPixel(validColor, x, y);
            }
    }

    if (stencil)
    {
        const int colorFillValue((0 * 0x100) / 4);
        const int colorDrawValue((1 * 0x100) / 4);
        const tcu::IVec4 colorFill(colorFillValue, colorFillValue, colorFillValue, 0xFF);
        const tcu::IVec4 colorDraw(colorDrawValue, colorDrawValue, colorDrawValue, 0xFF);
        const tcu::IVec4 colorEdge0(colorDraw);
        const tcu::IVec4 colorEdge1(colorFill);
        const tcu::IVec4 colorEdge2(colorDraw);
        const tcu::IVec4 colorEdge3(colorFill);
        const tcu::IVec4 colorEdgeR(colorEdge0); // SAMPLE_ZERO
        const tcu::IVec4 &colorEdge = sample == 0 ? colorEdge0 :
                                      sample == 1 ? colorEdge1 :
                                      sample == 2 ? colorEdge2 :
                                      sample == 3 ? colorEdge3 :
                                                    colorEdgeR;

        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
            {
                const int mx                 = width - 1 - x;
                const tcu::IVec4 &validColor = (y == mx) ? colorEdge : (y > mx) ? colorFill : colorDraw;

                access.setPixel(validColor, x, y);
            }
    }

    return image;
}

std::vector<float> DepthResolveImagelessTestInstance::getVertices(void)
{
    return {
        -1.0f, -1.0f, 0.0f, 1.0f, -1.0f, +1.0f, 0.0f, 1.0f, +1.0f, -1.0f, 0.0f, 1.0f,
        -1.0f, -1.0f, 0.5f, 1.0f, -1.0f, +1.0f, 0.5f, 1.0f, +1.0f, -1.0f, 0.5f, 1.0f,
    };
}

tcu::TestStatus DepthResolveImagelessTestInstance::iterate(void)
{
    const DeviceInterface &vk       = m_context.getDeviceInterface();
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue             = m_context.getUniversalQueue();
    Allocator &allocator            = m_context.getDefaultAllocator();

    const uint32_t sampleCount                  = 4u;
    const VkSampleCountFlagBits sampleCountFlag = sampleCountBitFromSampleCount(sampleCount);
    const tcu::Vec4 clearColor                  = tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    const VkFormat colorFormat                  = m_parameters.colorFormat;
    const VkDeviceSize colorBufferSize =
        m_imageExtent2D.width * m_imageExtent2D.height * tcu::getPixelSize(mapVkFormat(colorFormat));
    const VkImageSubresourceRange colorSubresRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);

    const Unique<VkImage> colorImage(
        makeImage(vk, device, makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage, sampleCountFlag)));
    const UniquePtr<Allocation> colorImageAlloc(bindImage(vk, device, allocator, *colorImage, MemoryRequirement::Any));
    const Unique<VkImageView> colorAttachment(
        makeImageView(vk, device, *colorImage, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorSubresRange));

    const Unique<VkImage> colorResolveImage(
        makeImage(vk, device, makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage)));
    const UniquePtr<Allocation> colorResolveImageAlloc(
        bindImage(vk, device, allocator, *colorResolveImage, MemoryRequirement::Any));
    const Unique<VkImageView> colorResolveAttachment(
        makeImageView(vk, device, *colorResolveImage, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorSubresRange));
    const Unique<VkBuffer> colorResolveBuffer(
        makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    const UniquePtr<Allocation> colorResolveBufferAlloc(
        bindBuffer(vk, device, allocator, *colorResolveBuffer, MemoryRequirement::HostVisible));

    const float clearDepth                      = 1.0f;
    const uint32_t clearStencil                 = 0u;
    const VkFormat dsFormat                     = m_parameters.dsFormat;
    const uint32_t dsImagePixelSize             = static_cast<uint32_t>(tcu::getPixelSize(mapVkFormat(dsFormat)));
    const VkImageAspectFlags dsAspectFlags      = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    const VkImageSubresourceRange dsSubresRange = makeImageSubresourceRange(dsAspectFlags, 0u, 1u, 0u, 1u);

    const VkDeviceSize depthBufferSize   = m_imageExtent2D.width * m_imageExtent2D.height * dsImagePixelSize;
    const VkFormat stencilBufferFormat   = getStencilBufferFormat(dsFormat);
    const uint32_t stencilPixelSize      = static_cast<uint32_t>(tcu::getPixelSize(mapVkFormat(stencilBufferFormat)));
    const VkDeviceSize stencilBufferSize = m_imageExtent2D.width * m_imageExtent2D.height * stencilPixelSize;

    const Unique<VkImage> dsImage(
        makeImage(vk, device, makeImageCreateInfo(dsFormat, m_imageExtent2D, m_dsImageUsage, sampleCountFlag)));
    const UniquePtr<Allocation> dsImageAlloc(bindImage(vk, device, allocator, *dsImage, MemoryRequirement::Any));
    const Unique<VkImageView> dsAttachment(
        makeImageView(vk, device, *dsImage, VK_IMAGE_VIEW_TYPE_2D, dsFormat, dsSubresRange));

    const Unique<VkImage> dsResolveImage(
        makeImage(vk, device, makeImageCreateInfo(dsFormat, m_imageExtent2D, m_dsImageUsage)));
    const UniquePtr<Allocation> dsResolveImageAlloc(
        bindImage(vk, device, allocator, *dsResolveImage, MemoryRequirement::Any));
    const Unique<VkImageView> dsResolveAttachment(
        makeImageView(vk, device, *dsResolveImage, VK_IMAGE_VIEW_TYPE_2D, dsFormat, dsSubresRange));
    const Unique<VkBuffer> depthResolveBuffer(
        makeBuffer(vk, device, depthBufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    const UniquePtr<Allocation> depthResolveBufferAlloc(
        bindBuffer(vk, device, allocator, *depthResolveBuffer, MemoryRequirement::HostVisible));
    const Unique<VkBuffer> stencilResolveBuffer(
        makeBuffer(vk, device, stencilBufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    const UniquePtr<Allocation> stencilResolveBufferAlloc(
        bindBuffer(vk, device, allocator, *stencilResolveBuffer, MemoryRequirement::HostVisible));

    const Unique<VkShaderModule> vertModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("vert"), 0u));
    const Unique<VkShaderModule> fragModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("frag"), 0u));
    const Unique<VkRenderPass> renderPass(
        makeRenderPass(vk, device, colorFormat, m_parameters.dsFormat, sampleCountFlag, sampleCountFlag));
    const Unique<VkFramebuffer> framebuffer(makeFramebuffer(
        vk, device, *renderPass, m_imageExtent2D, &colorFormat, m_colorImageUsage, &m_parameters.dsFormat,
        m_parameters.extendedFlags, m_dsImageUsage, ASPECT_COLOR | ASPECT_DEPTH_STENCIL));
    const Unique<VkPipelineLayout> pipelineLayout(makePipelineLayout(vk, device));
    const Unique<VkPipeline> pipeline(makeGraphicsPipeline(vk, device, *pipelineLayout, *renderPass, *vertModule,
                                                           *fragModule, m_imageExtent2D, ASPECT_DEPTH_STENCIL,
                                                           sampleCountFlag));
    const Unique<VkCommandPool> cmdPool(
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    const std::vector<float> vertexArray(getVertices());
    const uint32_t vertexCount(static_cast<uint32_t>(vertexArray.size() / 4u));
    const VkDeviceSize vertexArraySize(vertexArray.size() * sizeof(vertexArray[0]));
    const Unique<VkBuffer> vertexBuffer(makeBuffer(vk, device, vertexArraySize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));
    const UniquePtr<Allocation> vertexBufferAlloc(
        bindBuffer(vk, device, allocator, *vertexBuffer, MemoryRequirement::HostVisible));
    const VkDeviceSize vertexBufferOffset(0u);

    fillBuffer(vk, device, *vertexBufferAlloc, &vertexArray[0], vertexArraySize);

    beginCommandBuffer(vk, *cmdBuffer);
    {
        const VkImageView attachments[] = {*colorAttachment, *dsAttachment, *colorResolveAttachment,
                                           *dsResolveAttachment};
        const VkRenderPassAttachmentBeginInfo renderPassAttachmentBeginInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO, //  VkStructureType sType;
            nullptr,                                             //  const void* pNext;
            DE_LENGTH_OF_ARRAY(attachments),                     //  uint32_t attachmentCount;
            attachments                                          //  const VkImageView* pAttachments;
        };

        beginRenderPass(vk, *cmdBuffer, *renderPass, *framebuffer, makeRect2D(m_imageExtent2D), clearColor, clearDepth,
                        clearStencil, &renderPassAttachmentBeginInfo);
        {
            vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);

            vk.cmdBindVertexBuffers(*cmdBuffer, 0u, 1u, &*vertexBuffer, &vertexBufferOffset);

            vk.cmdDraw(*cmdBuffer, vertexCount, 1u, 0u, 0u);
        }
        endRenderPass(vk, *cmdBuffer);

        // Color resolve image copy
        {
            const VkImageMemoryBarrier preCopyBarrier =
                makeImageMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       *colorResolveImage, colorSubresRange);
            const VkBufferImageCopy region =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u));
            const VkBufferMemoryBarrier postCopyBarrier = makeBufferMemoryBarrier(
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *colorResolveBuffer, 0ull, VK_WHOLE_SIZE);

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &preCopyBarrier);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *colorResolveImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    *colorResolveBuffer, 1u, &region);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                  nullptr, 1u, &postCopyBarrier, 0u, nullptr);
        }

        // Depth/Stencil resolve image copy
        {
            const VkImageMemoryBarrier preCopyBarrier = makeImageMemoryBarrier(
                0u, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *dsResolveImage, dsSubresRange);
            const VkBufferImageCopy depthCopyRegion =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 0u, 1u));
            const VkBufferImageCopy stencilCopyRegion =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 0u, 1u));
            const VkBufferMemoryBarrier postCopyBarriers[] = {
                makeBufferMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *depthResolveBuffer,
                                        0ull, VK_WHOLE_SIZE),
                makeBufferMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *stencilResolveBuffer,
                                        0ull, VK_WHOLE_SIZE),
            };

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u,
                                  0u, nullptr, 0u, nullptr, 1u, &preCopyBarrier);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *dsResolveImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    *depthResolveBuffer, 1u, &depthCopyRegion);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *dsResolveImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    *stencilResolveBuffer, 1u, &stencilCopyRegion);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                  nullptr, DE_LENGTH_OF_ARRAY(postCopyBarriers), postCopyBarriers, 0u, nullptr);
        }
    }
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    {
        std::string result;

        if (!verifyBuffer(colorResolveBufferAlloc, colorFormat, "ResolveColor", ASPECT_COLOR))
            result += " ResolveColor";

        if (!verifyBuffer(depthResolveBufferAlloc, dsFormat, "ResolveDepth", ASPECT_DEPTH))
            result += " ResolveDepth";

        if (!verifyBuffer(stencilResolveBufferAlloc, stencilBufferFormat, "ResolveStencil", ASPECT_STENCIL))
            result += " ResolveStencil";

        // Parse color aspect of separate samples of multisample image
        for (uint32_t sampleNdx = 0; sampleNdx < sampleCount; ++sampleNdx)
        {
            const std::string name("Color" + de::toString(sampleNdx));
            const Unique<VkImage> imageSample(
                makeImage(vk, device, makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage)));
            const UniquePtr<Allocation> imageSampleAlloc(
                bindImage(vk, device, allocator, *imageSample, MemoryRequirement::Any));
            const Unique<VkBuffer> imageBuffer(
                makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
            const UniquePtr<Allocation> imageBufferAlloc(
                bindBuffer(vk, device, allocator, *imageBuffer, MemoryRequirement::HostVisible));

            readOneSampleFromMultisampleImage(colorFormat, colorImage, sampleNdx, colorFormat, imageSample, imageBuffer,
                                              ASPECT_COLOR);

            if (!verifyBuffer(imageBufferAlloc, colorFormat, name, ASPECT_COLOR, sampleNdx))
                result += " " + name;
        }

        // Parse depth aspect of separate samples of multisample image
        for (uint32_t sampleNdx = 0; sampleNdx < sampleCount; ++sampleNdx)
        {
            const std::string name("Depth" + de::toString(sampleNdx));
            const Unique<VkImage> imageSample(
                makeImage(vk, device, makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage)));
            const UniquePtr<Allocation> imageSampleAlloc(
                bindImage(vk, device, allocator, *imageSample, MemoryRequirement::Any));
            const Unique<VkBuffer> imageBuffer(
                makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
            const UniquePtr<Allocation> imageBufferAlloc(
                bindBuffer(vk, device, allocator, *imageBuffer, MemoryRequirement::HostVisible));

            readOneSampleFromMultisampleImage(dsFormat, dsImage, sampleNdx, colorFormat, imageSample, imageBuffer,
                                              ASPECT_DEPTH);

            if (!verifyBuffer(imageBufferAlloc, colorFormat, name, ASPECT_DEPTH, sampleNdx))
                result += " " + name;
        }

        // Parse stencil aspect of separate samples of multisample image
        for (uint32_t sampleNdx = 0; sampleNdx < sampleCount; ++sampleNdx)
        {
            const std::string name("Stencil" + de::toString(sampleNdx));
            const Unique<VkImage> imageSample(
                makeImage(vk, device, makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage)));
            const UniquePtr<Allocation> imageSampleAlloc(
                bindImage(vk, device, allocator, *imageSample, MemoryRequirement::Any));
            const Unique<VkBuffer> imageBuffer(
                makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
            const UniquePtr<Allocation> imageBufferAlloc(
                bindBuffer(vk, device, allocator, *imageBuffer, MemoryRequirement::HostVisible));

            readOneSampleFromMultisampleImage(dsFormat, dsImage, sampleNdx, colorFormat, imageSample, imageBuffer,
                                              ASPECT_STENCIL);

            if (!verifyBuffer(imageBufferAlloc, colorFormat, name, ASPECT_STENCIL, sampleNdx))
                result += " " + name;
        }

        if (result.empty())
            return tcu::TestStatus::pass("Pass");
        else
            return tcu::TestStatus::fail("Following parts of image are incorrect:" + result);
    }
}

class MultisubpassTestInstance : public ColorImagelessTestInstance
{
public:
    MultisubpassTestInstance(Context &context, const TestParameters &parameters);

protected:
    virtual tcu::TestStatus iterate(void);

    virtual std::vector<float> getVertices(void);

    virtual MovePtr<tcu::TextureLevel> generateReferenceImage(const tcu::TextureFormat &textureFormat,
                                                              const AspectFlags aspectFlags, const uint32_t sample,
                                                              const uint32_t subpass);
};

MultisubpassTestInstance::MultisubpassTestInstance(Context &context, const TestParameters &parameters)
    : ColorImagelessTestInstance(context, parameters)
{
}

std::vector<float> MultisubpassTestInstance::getVertices(void)
{
    return {
        -1.0f, 0.0f,  0.0f, 1.0f, -1.0f, +1.0f, 0.0f, 1.0f, +1.0f, 0.0f,  0.0f, 1.0f,
        -1.0f, +1.0f, 0.0f, 1.0f, +1.0f, 0.0f,  0.0f, 1.0f, +1.0f, +1.0f, 0.0f, 1.0f,
    };
}

MovePtr<tcu::TextureLevel> MultisubpassTestInstance::generateReferenceImage(const tcu::TextureFormat &textureFormat,
                                                                            const AspectFlags aspectFlags,
                                                                            const uint32_t sample,
                                                                            const uint32_t subpass)
{
    const int width  = m_imageExtent2D.width;
    const int height = m_imageExtent2D.height;
    const tcu::Vec4 colorDraw0(0.0f, 0.0f, 1.0f, 1.0f);
    const tcu::Vec4 colorFill0(tcu::RGBA::black().toVec());
    const tcu::Vec4 colorDraw1(colorDraw0.x(), 1.0f, colorDraw0.z(), 1.0f);
    const tcu::Vec4 colorFill1(colorFill0.x(), 1.0f, colorFill0.z(), 1.0f);
    const tcu::Vec4 &colorDraw((subpass == 0) ? colorDraw0 : colorDraw1);
    const tcu::Vec4 &colorFill((subpass == 0) ? colorFill0 : colorFill1);
    MovePtr<tcu::TextureLevel> image(new tcu::TextureLevel(textureFormat, width, height));
    tcu::PixelBufferAccess access(image->getAccess());

    DE_UNREF(aspectFlags);
    DE_ASSERT(aspectFlags == ASPECT_COLOR);
    DE_UNREF(sample);
    DE_ASSERT(sample == NO_SAMPLE);
    DE_ASSERT(subpass != NO_SUBPASS);

    for (int y = 0; y < height; ++y)
    {
        const tcu::Vec4 &validColor = (y < height / 2) ? colorFill : colorDraw;

        for (int x = 0; x < width; ++x)
            access.setPixel(validColor, x, y);
    }

    return image;
}

tcu::TestStatus MultisubpassTestInstance::iterate(void)
{
    const DeviceInterface &vk       = m_context.getDeviceInterface();
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue             = m_context.getUniversalQueue();
    Allocator &allocator            = m_context.getDefaultAllocator();

    const tcu::Vec4 clearColor = tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    const VkFormat colorFormat = m_parameters.colorFormat;
    const VkDeviceSize colorBufferSize =
        m_imageExtent2D.width * m_imageExtent2D.height * tcu::getPixelSize(mapVkFormat(colorFormat));
    const VkImageSubresourceRange colorSubresRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);

    const Unique<VkImage> color0Image(makeImage(
        vk, device,
        makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)));
    const UniquePtr<Allocation> color0ImageAlloc(
        bindImage(vk, device, allocator, *color0Image, MemoryRequirement::Any));
    const Unique<VkImageView> color0Attachment(
        makeImageView(vk, device, *color0Image, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorSubresRange));
    const Unique<VkBuffer> color0Buffer(makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    const UniquePtr<Allocation> color0BufferAlloc(
        bindBuffer(vk, device, allocator, *color0Buffer, MemoryRequirement::HostVisible));

    const Unique<VkImage> color1Image(makeImage(
        vk, device,
        makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)));
    const UniquePtr<Allocation> color1ImageAlloc(
        bindImage(vk, device, allocator, *color1Image, MemoryRequirement::Any));
    const Unique<VkImageView> color1Attachment(
        makeImageView(vk, device, *color1Image, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorSubresRange));
    const Unique<VkBuffer> color1Buffer(makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    const UniquePtr<Allocation> color1BufferAlloc(
        bindBuffer(vk, device, allocator, *color1Buffer, MemoryRequirement::HostVisible));

    const VkDescriptorType descriptorType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT);
    const Unique<VkDescriptorSetLayout> descriptorSetLayout(
        DescriptorSetLayoutBuilder().addSingleBinding(descriptorType, VK_SHADER_STAGE_FRAGMENT_BIT).build(vk, device));
    const Unique<VkDescriptorPool> descriptorPool(
        DescriptorPoolBuilder()
            .addType(descriptorType)
            .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u));
    const Unique<VkDescriptorSet> descriptorSet(makeDescriptorSet(vk, device, *descriptorPool, *descriptorSetLayout));
    const VkDescriptorImageInfo imageDescriptorInfo(
        makeDescriptorImageInfo(VK_NULL_HANDLE, *color0Attachment, VK_IMAGE_LAYOUT_GENERAL));

    DescriptorSetUpdateBuilder()
        .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u), descriptorType,
                     &imageDescriptorInfo)
        .update(vk, device);

    const Unique<VkRenderPass> renderPass(makeRenderPass(vk, device, colorFormat, nullptr));
    const Unique<VkFramebuffer> framebuffer(makeFramebuffer(vk, device, *renderPass, m_imageExtent2D, &colorFormat,
                                                            m_colorImageUsage, &m_parameters.dsFormat,
                                                            m_parameters.extendedFlags, 0u, ASPECT_NONE, 1u));
    const Unique<VkCommandPool> cmdPool(
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    const Unique<VkShaderModule> vertModule0(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("vert"), 0u));
    const Unique<VkShaderModule> fragModule0(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("frag"), 0u));
    const Unique<VkPipelineLayout> pipelineLayout0(makePipelineLayout(vk, device));
    const Unique<VkPipeline> pipeline0(
        makeGraphicsPipeline(vk, device, *pipelineLayout0, *renderPass, *vertModule0, *fragModule0, m_imageExtent2D));

    const Unique<VkShaderModule> vertModule1(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("vert1"), 0u));
    const Unique<VkShaderModule> fragModule1(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("frag1"), 0u));
    const Unique<VkPipelineLayout> pipelineLayout1(makePipelineLayout(vk, device, 1u, &*descriptorSetLayout));
    const Unique<VkPipeline> pipeline1(makeGraphicsPipeline(vk, device, *pipelineLayout1, *renderPass, *vertModule1,
                                                            *fragModule1, m_imageExtent2D, 0u, VK_SAMPLE_COUNT_1_BIT,
                                                            1u));

    const std::vector<float> vertex0Array(getVertices());
    const uint32_t vertex0Count(static_cast<uint32_t>(vertex0Array.size() / 4u));
    const VkDeviceSize vertex0ArraySize(vertex0Array.size() * sizeof(vertex0Array[0]));
    const Unique<VkBuffer> vertex0Buffer(makeBuffer(vk, device, vertex0ArraySize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));
    const UniquePtr<Allocation> vertex0BufferAlloc(
        bindBuffer(vk, device, allocator, *vertex0Buffer, MemoryRequirement::HostVisible));
    const VkDeviceSize vertex0BufferOffset(0u);

    const std::vector<float> vertex1Array(getFullQuadVertices());
    const uint32_t vertex1Count(static_cast<uint32_t>(vertex1Array.size() / 4u));
    const VkDeviceSize vertex1ArraySize(vertex1Array.size() * sizeof(vertex1Array[0]));
    const Unique<VkBuffer> vertex1Buffer(makeBuffer(vk, device, vertex1ArraySize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));
    const UniquePtr<Allocation> vertex1BufferAlloc(
        bindBuffer(vk, device, allocator, *vertex1Buffer, MemoryRequirement::HostVisible));
    const VkDeviceSize vertex1BufferOffset(0u);

    fillBuffer(vk, device, *vertex0BufferAlloc, &vertex0Array[0], vertex0ArraySize);
    fillBuffer(vk, device, *vertex1BufferAlloc, &vertex1Array[0], vertex1ArraySize);

    beginCommandBuffer(vk, *cmdBuffer);
    {
        const VkImageView attachments[]                                     = {*color0Attachment, *color1Attachment};
        const VkRenderPassAttachmentBeginInfo renderPassAttachmentBeginInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO, //  VkStructureType sType;
            nullptr,                                             //  const void* pNext;
            DE_LENGTH_OF_ARRAY(attachments),                     //  uint32_t attachmentCount;
            &attachments[0]                                      //  const VkImageView* pAttachments;
        };

        beginRenderPass(vk, *cmdBuffer, *renderPass, *framebuffer, makeRect2D(m_imageExtent2D), clearColor,
                        &renderPassAttachmentBeginInfo);
        {
            {
                vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline0);

                vk.cmdBindVertexBuffers(*cmdBuffer, 0u, 1u, &*vertex0Buffer, &vertex0BufferOffset);

                vk.cmdDraw(*cmdBuffer, vertex0Count, 1u, 0u, 0u);
            }

            vk.cmdNextSubpass(*cmdBuffer, VK_SUBPASS_CONTENTS_INLINE);

            {
                vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline1);

                vk.cmdBindVertexBuffers(*cmdBuffer, 0u, 1u, &*vertex1Buffer, &vertex1BufferOffset);

                vk.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipelineLayout1, 0u, 1u,
                                         &descriptorSet.get(), 0u, nullptr);

                vk.cmdDraw(*cmdBuffer, vertex1Count, 1u, 0u, 0u);
            }
        }
        endRenderPass(vk, *cmdBuffer);

        // Subpass0 color image copy
        {
            const VkImageMemoryBarrier preCopyBarrier = makeImageMemoryBarrier(
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *color0Image, colorSubresRange);
            const VkBufferImageCopy region =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u));
            const VkBufferMemoryBarrier postCopyBarrier = makeBufferMemoryBarrier(
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *color0Buffer, 0ull, VK_WHOLE_SIZE);

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &preCopyBarrier);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *color0Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *color0Buffer, 1u,
                                    &region);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                  nullptr, 1u, &postCopyBarrier, 0u, nullptr);
        }

        // Subpass1 color image copy
        {
            const VkImageMemoryBarrier preCopyBarrier = makeImageMemoryBarrier(
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *color1Image, colorSubresRange);
            const VkBufferImageCopy region =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u));
            const VkBufferMemoryBarrier postCopyBarrier = makeBufferMemoryBarrier(
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *color1Buffer, 0ull, VK_WHOLE_SIZE);

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &preCopyBarrier);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *color1Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *color1Buffer, 1u,
                                    &region);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                  nullptr, 1u, &postCopyBarrier, 0u, nullptr);
        }
    }
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    {
        std::string result;

        if (!verifyBuffer(color0BufferAlloc, colorFormat, "ColorSubpass0", ASPECT_COLOR, NO_SAMPLE, 0u))
            result += " ColorSubpass0";

        if (!verifyBuffer(color1BufferAlloc, colorFormat, "ColorSubpass1", ASPECT_COLOR, NO_SAMPLE, 1u))
            result += " ColorSubpass1";

        if (result.empty())
            return tcu::TestStatus::pass("Pass");
        else
            return tcu::TestStatus::fail("Following parts of image are incorrect:" + result);
    }
}

class DifferentAttachmentsTestInstance : public ColorImagelessTestInstance
{
public:
    DifferentAttachmentsTestInstance(Context &context, const TestParameters &parameters);

protected:
    virtual tcu::TestStatus iterate(void);

    virtual std::vector<float> getVertices(void);

    virtual MovePtr<tcu::TextureLevel> generateReferenceImage(const tcu::TextureFormat &textureFormat,
                                                              const AspectFlags aspectFlags, const uint32_t sample,
                                                              const uint32_t subpass);
};

DifferentAttachmentsTestInstance::DifferentAttachmentsTestInstance(Context &context, const TestParameters &parameters)
    : ColorImagelessTestInstance(context, parameters)
{
}

std::vector<float> DifferentAttachmentsTestInstance::getVertices(void)
{
    return {
        -1.0f, 0.0f,  0.0f, 1.0f, -1.0f, +1.0f, 0.0f, 1.0f, +1.0f, 0.0f,  0.0f, 1.0f,
        -1.0f, +1.0f, 0.0f, 1.0f, +1.0f, 0.0f,  0.0f, 1.0f, +1.0f, +1.0f, 0.0f, 1.0f,
    };
}

MovePtr<tcu::TextureLevel> DifferentAttachmentsTestInstance::generateReferenceImage(
    const tcu::TextureFormat &textureFormat, const AspectFlags aspectFlags, const uint32_t sample, const uint32_t)
{
    const int width  = m_imageExtent2D.width;
    const int height = m_imageExtent2D.height;
    const tcu::Vec4 colorDraw(0.0f, 0.0f, 1.0f, 1.0f);
    const tcu::Vec4 colorFill(tcu::RGBA::black().toVec());
    MovePtr<tcu::TextureLevel> image(new tcu::TextureLevel(textureFormat, width, height));
    tcu::PixelBufferAccess access(image->getAccess());

    DE_UNREF(aspectFlags);
    DE_ASSERT(aspectFlags == ASPECT_COLOR);
    DE_UNREF(sample);
    DE_ASSERT(sample == NO_SAMPLE);

    for (int y = 0; y < height; ++y)
    {
        const tcu::Vec4 &validColor = (y < height / 2) ? colorFill : colorDraw;

        for (int x = 0; x < width; ++x)
            access.setPixel(validColor, x, y);
    }

    return image;
}

tcu::TestStatus DifferentAttachmentsTestInstance::iterate(void)
{
    const DeviceInterface &vk       = m_context.getDeviceInterface();
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const VkQueue queue             = m_context.getUniversalQueue();
    Allocator &allocator            = m_context.getDefaultAllocator();

    const tcu::Vec4 clearColor = tcu::Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    const VkFormat colorFormat = m_parameters.colorFormat;
    const VkDeviceSize colorBufferSize =
        m_imageExtent2D.width * m_imageExtent2D.height * tcu::getPixelSize(mapVkFormat(colorFormat));
    const VkImageSubresourceRange colorSubresRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);

    const Unique<VkImage> color0Image(makeImage(
        vk, device,
        makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)));
    const UniquePtr<Allocation> color0ImageAlloc(
        bindImage(vk, device, allocator, *color0Image, MemoryRequirement::Any));
    const Unique<VkImageView> color0Attachment(
        makeImageView(vk, device, *color0Image, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorSubresRange));
    const Unique<VkBuffer> color0Buffer(makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    const UniquePtr<Allocation> color0BufferAlloc(
        bindBuffer(vk, device, allocator, *color0Buffer, MemoryRequirement::HostVisible));

    const Unique<VkImage> color1Image(makeImage(
        vk, device,
        makeImageCreateInfo(colorFormat, m_imageExtent2D, m_colorImageUsage | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)));
    const UniquePtr<Allocation> color1ImageAlloc(
        bindImage(vk, device, allocator, *color1Image, MemoryRequirement::Any));
    const Unique<VkImageView> color1Attachment(
        makeImageView(vk, device, *color1Image, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorSubresRange));
    const Unique<VkBuffer> color1Buffer(makeBuffer(vk, device, colorBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    const UniquePtr<Allocation> color1BufferAlloc(
        bindBuffer(vk, device, allocator, *color1Buffer, MemoryRequirement::HostVisible));

    const Unique<VkRenderPass> renderPass(makeSingleAttachmentRenderPass(vk, device, colorFormat, nullptr));
    const Unique<VkFramebuffer> framebuffer(makeFramebuffer(vk, device, *renderPass, m_imageExtent2D, &colorFormat,
                                                            m_colorImageUsage, &m_parameters.dsFormat,
                                                            m_parameters.extendedFlags));
    const Unique<VkCommandPool> cmdPool(
        createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    const Unique<VkShaderModule> vertModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("vert"), 0u));
    const Unique<VkShaderModule> fragModule(
        createShaderModule(vk, device, m_context.getBinaryCollection().get("frag"), 0u));
    const Unique<VkPipelineLayout> pipelineLayout(makePipelineLayout(vk, device));
    const Unique<VkPipeline> pipeline(
        makeGraphicsPipeline(vk, device, *pipelineLayout, *renderPass, *vertModule, *fragModule, m_imageExtent2D));

    const std::vector<float> vertexArray(getVertices());
    const uint32_t vertexCount(static_cast<uint32_t>(vertexArray.size() / 4u));
    const VkDeviceSize vertexArraySize(vertexArray.size() * sizeof(vertexArray[0]));
    const Unique<VkBuffer> vertexBuffer(makeBuffer(vk, device, vertexArraySize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));
    const UniquePtr<Allocation> vertexBufferAlloc(
        bindBuffer(vk, device, allocator, *vertexBuffer, MemoryRequirement::HostVisible));
    const VkDeviceSize vertexBufferOffset(0u);

    fillBuffer(vk, device, *vertexBufferAlloc, &vertexArray[0], vertexArraySize);

    beginCommandBuffer(vk, *cmdBuffer);
    {
        const VkRenderPassAttachmentBeginInfo renderPassAttachmentBeginInfo0 = {
            VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO, //  VkStructureType sType;
            nullptr,                                             //  const void* pNext;
            1u,                                                  //  uint32_t attachmentCount;
            &*color0Attachment                                   //  const VkImageView* pAttachments;
        };

        beginRenderPass(vk, *cmdBuffer, *renderPass, *framebuffer, makeRect2D(m_imageExtent2D), clearColor,
                        &renderPassAttachmentBeginInfo0);
        {
            vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);

            vk.cmdBindVertexBuffers(*cmdBuffer, 0u, 1u, &*vertexBuffer, &vertexBufferOffset);

            vk.cmdDraw(*cmdBuffer, vertexCount, 1u, 0u, 0u);
        }
        endRenderPass(vk, *cmdBuffer);

        const VkRenderPassAttachmentBeginInfo renderPassAttachmentBeginInfo1 = {
            VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO, //  VkStructureType sType;
            nullptr,                                             //  const void* pNext;
            1u,                                                  //  uint32_t attachmentCount;
            &*color1Attachment                                   //  const VkImageView* pAttachments;
        };

        beginRenderPass(vk, *cmdBuffer, *renderPass, *framebuffer, makeRect2D(m_imageExtent2D), clearColor,
                        &renderPassAttachmentBeginInfo1);
        {
            vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);

            vk.cmdBindVertexBuffers(*cmdBuffer, 0u, 1u, &*vertexBuffer, &vertexBufferOffset);

            vk.cmdDraw(*cmdBuffer, vertexCount, 1u, 0u, 0u);
        }
        endRenderPass(vk, *cmdBuffer);

        // Subpass0 color image copy
        {
            const VkImageMemoryBarrier preCopyBarrier = makeImageMemoryBarrier(
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *color0Image, colorSubresRange);
            const VkBufferImageCopy region =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u));
            const VkBufferMemoryBarrier postCopyBarrier = makeBufferMemoryBarrier(
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *color0Buffer, 0ull, VK_WHOLE_SIZE);

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &preCopyBarrier);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *color0Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *color0Buffer, 1u,
                                    &region);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                  nullptr, 1u, &postCopyBarrier, 0u, nullptr);
        }

        // Subpass1 color image copy
        {
            const VkImageMemoryBarrier preCopyBarrier = makeImageMemoryBarrier(
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *color1Image, colorSubresRange);
            const VkBufferImageCopy region =
                makeBufferImageCopy(makeExtent3D(m_imageExtent2D.width, m_imageExtent2D.height, 1u),
                                    makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u));
            const VkBufferMemoryBarrier postCopyBarrier = makeBufferMemoryBarrier(
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *color1Buffer, 0ull, VK_WHOLE_SIZE);

            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &preCopyBarrier);
            vk.cmdCopyImageToBuffer(*cmdBuffer, *color1Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *color1Buffer, 1u,
                                    &region);
            vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                  nullptr, 1u, &postCopyBarrier, 0u, nullptr);
        }
    }
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    {
        std::string result;

        if (!verifyBuffer(color0BufferAlloc, colorFormat, "ColorSubpass0", ASPECT_COLOR, NO_SAMPLE, 0u))
            result += " ColorSubpass0";

        if (!verifyBuffer(color1BufferAlloc, colorFormat, "ColorSubpass1", ASPECT_COLOR, NO_SAMPLE, 1u))
            result += " ColorSubpass1";

        if (result.empty())
            return tcu::TestStatus::pass("Pass");
        else
            return tcu::TestStatus::fail("Following parts of image are incorrect:" + result);
    }
}

class BaseTestCase : public TestCase
{
public:
    BaseTestCase(tcu::TestContext &context, const std::string &name, const TestParameters &parameters);
    virtual ~BaseTestCase(void) = default;

protected:
    virtual void checkSupport(Context &context) const;
    void checkImageFormatProperties(Context &context, const VkFormat format, const VkImageUsageFlags imageUsageFlags,
                                    const VkExtent2D &requiredSize2D,
                                    const VkImageCreateFlags imageCreateFlags     = static_cast<VkImageCreateFlags>(0u),
                                    const VkSampleCountFlags requiredSampleCounts = VK_SAMPLE_COUNT_1_BIT) const;
    virtual void initPrograms(SourceCollections &programCollection) const;
    virtual TestInstance *createInstance(Context &context) const;

    const TestParameters m_parameters;
};

BaseTestCase::BaseTestCase(tcu::TestContext &context, const std::string &name, const TestParameters &parameters)
    : TestCase(context, name)
    , m_parameters(parameters)
{
}

void BaseTestCase::checkSupport(Context &context) const
{
    const auto imageExtent = vk::makeExtent2D(32u, 32u);

    VkImageUsageFlags colorImageUsage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    VkImageUsageFlags dsImageUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    if ((m_parameters.testType == TEST_TYPE_COLOR) || (m_parameters.testType == TEST_TYPE_DEPTH_STENCIL) ||
        (m_parameters.testType == TEST_TYPE_MULTISUBPASS) || (m_parameters.testType == TEST_TYPE_DIFFERENT_ATTACHMENTS))
    {
        context.requireDeviceFunctionality("VK_KHR_imageless_framebuffer");

        const auto &imagelessFramebufferFeatures(context.getImagelessFramebufferFeatures());
        if (imagelessFramebufferFeatures.imagelessFramebuffer == false)
            TCU_THROW(NotSupportedError, "Imageless framebuffer is not supported");

        checkImageFormatProperties(context, m_parameters.colorFormat, colorImageUsage, imageExtent);

        if (m_parameters.testType == TEST_TYPE_DEPTH_STENCIL)
            checkImageFormatProperties(context, m_parameters.dsFormat, dsImageUsage, imageExtent);
    }
    else if (m_parameters.testType == TEST_TYPE_COLOR_RESOLVE ||
             m_parameters.testType == TEST_TYPE_DEPTH_STENCIL_RESOLVE)
    {
        if (!context.getDeviceProperties().limits.standardSampleLocations)
            TCU_THROW(NotSupportedError, "Non-standard sample locations are not supported");

        colorImageUsage |= VK_IMAGE_USAGE_SAMPLED_BIT;
        checkImageFormatProperties(context, m_parameters.colorFormat, colorImageUsage, imageExtent);

        if (m_parameters.testType == TEST_TYPE_DEPTH_STENCIL_RESOLVE)
        {
            context.requireDeviceFunctionality("VK_KHR_depth_stencil_resolve");

            dsImageUsage |= VK_IMAGE_USAGE_SAMPLED_BIT;
            checkImageFormatProperties(context, m_parameters.dsFormat, dsImageUsage, imageExtent);
        }
    }
#ifndef CTS_USES_VULKANSC
    else if (m_parameters.testType == TEST_TYPE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED)
    {
        context.requireDeviceFunctionality("VK_KHR_imageless_framebuffer");
        context.requireDeviceFunctionality("VK_KHR_create_renderpass2");
        context.requireDeviceFunctionality("VK_EXT_multisampled_render_to_single_sampled");

        if (!context.getDeviceProperties().limits.standardSampleLocations)
            TCU_THROW(NotSupportedError, "Non-standard sample locations are not supported");

        colorImageUsage |= VK_IMAGE_USAGE_SAMPLED_BIT;
        checkImageFormatProperties(context, m_parameters.colorFormat, colorImageUsage, imageExtent,
                                   VK_IMAGE_CREATE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED_BIT_EXT,
                                   VK_SAMPLE_COUNT_4_BIT);
    }

    if (m_parameters.extendedFlags)
        context.requireDeviceFunctionality(VK_KHR_EXTENDED_FLAGS_EXTENSION_NAME);
#endif
}

void BaseTestCase::checkImageFormatProperties(Context &context, const VkFormat format,
                                              const VkImageUsageFlags imageUsageFlags, const VkExtent2D &requiredSize2D,
                                              const VkImageCreateFlags imageCreateFlags,
                                              const VkSampleCountFlags requiredSampleCounts) const
{
    const InstanceInterface &vki      = context.getInstanceInterface();
    const VkPhysicalDevice physDevice = context.getPhysicalDevice();
    const VkImageType imageType       = VK_IMAGE_TYPE_2D;
    const VkImageTiling imageTiling   = VK_IMAGE_TILING_OPTIMAL;
    const uint32_t requiredLayers     = 1u;
    const VkExtent3D requiredSize     = makeExtent3D(requiredSize2D.height, requiredSize2D.width, 1u);

    VkImageFormatProperties imageFormatProperties;
    VkResult result;

    std::memset(&imageFormatProperties, 0, sizeof(imageFormatProperties));

    result = vki.getPhysicalDeviceImageFormatProperties(physDevice, format, imageType, imageTiling, imageUsageFlags,
                                                        imageCreateFlags, &imageFormatProperties);

    if (result != VK_SUCCESS || imageFormatProperties.maxArrayLayers < requiredLayers ||
        imageFormatProperties.maxExtent.height < requiredSize.height ||
        imageFormatProperties.maxExtent.width < requiredSize.width ||
        imageFormatProperties.maxExtent.depth < requiredSize.depth)
    {
        TCU_THROW(NotSupportedError, "Depth/stencil format is not supported");
    }

    if ((imageFormatProperties.sampleCounts & requiredSampleCounts) != requiredSampleCounts)
        TCU_THROW(NotSupportedError, "Sample count is not supported");
}

void BaseTestCase::initPrograms(SourceCollections &programCollection) const
{
    // Vertex shader
    {
        std::ostringstream src;

        if (m_parameters.testType == TEST_TYPE_COLOR || m_parameters.testType == TEST_TYPE_COLOR_RESOLVE ||
            m_parameters.testType == TEST_TYPE_DEPTH_STENCIL ||
            m_parameters.testType == TEST_TYPE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED)
        {
            src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_440) << "\n"
                << "\n"
                << "layout(location = 0) in highp vec4 a_position;\n"
                << "layout(location = 0) out highp vec4 a_color;\n"
                << "\n"
                << "void main (void)\n"
                << "{\n"
                << "    gl_Position = a_position;\n"
                << "    if (gl_VertexIndex < 6)\n"
                << "        a_color = vec4(0.75f, 0.75f, 0.75f, 1.0f);\n"
                << "    else\n"
                << "        a_color = vec4(1.00f, 1.00f, 1.00f, 1.0f);\n"
                << "}\n";
        }

        if (m_parameters.testType == TEST_TYPE_DEPTH_STENCIL_RESOLVE)
        {
            src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_440) << "\n"
                << "\n"
                << "layout(location = 0) in highp vec4 a_position;\n"
                << "layout(location = 0) out highp vec4 a_color;\n"
                << "\n"
                << "void main (void)\n"
                << "{\n"
                << "    gl_Position = a_position;\n"
                << "    if (gl_VertexIndex < 3)\n"
                << "        a_color = vec4(0.00f, 0.00f, 1.00f, 1.0f);\n"
                << "    else\n"
                << "        a_color = vec4(0.00f, 1.00f, 0.00f, 1.0f);\n"
                << "}\n";
        }

        if (m_parameters.testType == TEST_TYPE_MULTISUBPASS || m_parameters.testType == TEST_TYPE_DIFFERENT_ATTACHMENTS)
        {
            src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_440) << "\n"
                << "\n"
                << "layout(location = 0) in highp vec4 a_position;\n"
                << "layout(location = 0) out highp vec4 a_color;\n"
                << "\n"
                << "void main (void)\n"
                << "{\n"
                << "    gl_Position = a_position;\n"
                << "    a_color = vec4(0.0f, 0.0f, 1.0f, 1.0f);\n"
                << "}\n";
        }

        programCollection.glslSources.add("vert") << glu::VertexSource(src.str());
    }

    // Fragment shader
    {
        std::ostringstream src;

        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_440) << "\n"
            << "\n"
            << "layout(location = 0) in highp vec4 a_color;\n"
            << "layout(location = 0) out highp vec4 o_color;\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    o_color = a_color;\n"
            << "}\n";

        programCollection.glslSources.add("frag") << glu::FragmentSource(src.str());
    }

    // Additional shaders
    if (m_parameters.testType == TEST_TYPE_COLOR_RESOLVE || m_parameters.testType == TEST_TYPE_DEPTH_STENCIL_RESOLVE)
    {
        // Vertex shader
        {
            std::ostringstream src;

            src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_440) << "\n"
                << "\n"
                << "layout(location = 0) in highp vec4 a_position;\n"
                << "\n"
                << "void main (void)\n"
                << "{\n"
                << "    gl_Position = a_position;\n"
                << "}\n";

            programCollection.glslSources.add("demultisample-vert") << glu::VertexSource(src.str());
        }

        // Fragment shader
        {
            // Color
            {
                std::ostringstream src;

                src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_440) << "\n"
                    << "\n"
                    << "layout(set = 0, binding = 0) uniform sampler2DMS u_ms_image_sampler;\n"
                    << "layout(push_constant) uniform PushConstantsBlock {\n"
                    << "    highp int sampleID;\n"
                    << "} pushConstants;\n"
                    << "layout(location = 0) out highp vec4 o_color;\n"
                    << "\n"
                    << "void main (void)\n"
                    << "{\n"
                    << "    o_color = texelFetch(u_ms_image_sampler, ivec2(gl_FragCoord.xy), pushConstants.sampleID);\n"
                    << "}\n";

                programCollection.glslSources.add("demultisample-color-frag") << glu::FragmentSource(src.str());
            }

            // Depth
            {
                std::ostringstream src;

                // Depth-component textures are treated as one-component floating-point textures.
                src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_440) << "\n"
                    << "\n"
                    << "layout(binding = 0) uniform sampler2DMS u_ms_image_sampler;\n"
                    << "layout(push_constant) uniform PushConstantsBlock {\n"
                    << "    highp int sampleID;\n"
                    << "} pushConstants;\n"
                    << "layout(location = 0) out highp vec4 o_color;\n"
                    << "\n"
                    << "void main (void)\n"
                    << "{\n"
                    << "    vec4 val = texelFetch(u_ms_image_sampler, ivec2(gl_FragCoord.xy), "
                       "pushConstants.sampleID);\n"
                    << "    o_color = vec4(val.x, val.x, val.x, 1.0);\n"
                    << "}\n";

                programCollection.glslSources.add("demultisample-depth-frag") << glu::FragmentSource(src.str());
            }

            // Stencil
            {
                std::ostringstream src;

                // Stencil-component textures are treated as one-component unsigned integer textures.
                src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_440) << "\n"
                    << "\n"
                    << "layout(binding = 0) uniform usampler2DMS u_ms_image_sampler;\n"
                    << "layout(push_constant) uniform PushConstantsBlock {\n"
                    << "    highp int sampleID;\n"
                    << "} pushConstants;\n"
                    << "layout(location = 0) out highp vec4 o_color;\n"
                    << "\n"
                    << "void main (void)\n"
                    << "{\n"
                    << "    uvec4 uVal = texelFetch(u_ms_image_sampler, ivec2(gl_FragCoord.xy), "
                       "pushConstants.sampleID);\n"
                    << "    float val = float(uVal.x) / 4.0f;\n"
                    << "    o_color = vec4(val, val, val, 1.0);\n"
                    << "}\n";

                programCollection.glslSources.add("demultisample-stencil-frag") << glu::FragmentSource(src.str());
            }
        }
    }

    if (m_parameters.testType == TEST_TYPE_MULTISUBPASS)
    {
        // Vertex shader
        {
            std::ostringstream src;

            src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_440) << "\n"
                << "\n"
                << "layout(location = 0) in highp vec4 a_position;\n"
                << "\n"
                << "void main (void)\n"
                << "{\n"
                << "    gl_Position = a_position;\n"
                << "}\n";

            programCollection.glslSources.add("vert1") << glu::VertexSource(src.str());
        }

        // Fragment shader
        {
            std::ostringstream src;

            src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_440) << "\n"
                << "\n"
                << "layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput u_colors;\n"
                << "layout(location = 0) out highp vec4 o_color;\n"
                << "\n"
                << "void main (void)\n"
                << "{\n"
                << "    o_color = subpassLoad(u_colors);\n"
                << "    o_color.g = 1.0f;\n"
                << "    o_color.a = 1.0f;\n"
                << "}\n";

            programCollection.glslSources.add("frag1") << glu::FragmentSource(src.str());
        }
    }

    return;
}

TestInstance *BaseTestCase::createInstance(Context &context) const
{
    if (m_parameters.testType == TEST_TYPE_COLOR)
        return new ColorImagelessTestInstance(context, m_parameters);

    if (m_parameters.testType == TEST_TYPE_DEPTH_STENCIL)
        return new DepthImagelessTestInstance(context, m_parameters);

    if (m_parameters.testType == TEST_TYPE_COLOR_RESOLVE)
        return new ColorResolveImagelessTestInstance(context, m_parameters);

    if (m_parameters.testType == TEST_TYPE_DEPTH_STENCIL_RESOLVE)
        return new DepthResolveImagelessTestInstance(context, m_parameters);

    if (m_parameters.testType == TEST_TYPE_MULTISUBPASS)
        return new MultisubpassTestInstance(context, m_parameters);

    if (m_parameters.testType == TEST_TYPE_DIFFERENT_ATTACHMENTS)
        return new DifferentAttachmentsTestInstance(context, m_parameters);

#ifndef CTS_USES_VULKANSC
    if (m_parameters.testType == TEST_TYPE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED)
        return new MultisampledRenderToSingleSampledTestInstance(context, m_parameters);
#endif

    TCU_THROW(InternalError, "Unknown test type specified");
}

tcu::TestNode *imagelessColorTests(tcu::TestContext &testCtx, bool extendedFlags)
{
    TestParameters parameters = {
        TEST_TYPE_COLOR,          //  TestType testType;
        VK_FORMAT_R8G8B8A8_UNORM, //  VkFormat colorFormat;
        VK_FORMAT_UNDEFINED,      //  VkFormat dsFormat;
        extendedFlags,            // bool extendedFlags
    };

    // Imageless color attachment test
    return new BaseTestCase(testCtx, "color", parameters);
}

tcu::TestNode *imagelessDepthStencilTests(tcu::TestContext &testCtx, bool extendedFlags)
{
    TestParameters parameters = {
        TEST_TYPE_DEPTH_STENCIL,     //  TestType testType;
        VK_FORMAT_R8G8B8A8_UNORM,    //  VkFormat colorFormat;
        VK_FORMAT_D24_UNORM_S8_UINT, //  VkFormat dsFormat;
        extendedFlags,               // bool extendedFlags
    };

    // Imageless depth/stencil attachment test
    return new BaseTestCase(testCtx, "depth_stencil", parameters);
}

tcu::TestNode *imagelessColorResolveTests(tcu::TestContext &testCtx, bool extendedFlags)
{
    TestParameters parameters = {
        TEST_TYPE_COLOR_RESOLVE,  //  TestType testType;
        VK_FORMAT_R8G8B8A8_UNORM, //  VkFormat colorFormat;
        VK_FORMAT_UNDEFINED,      //  VkFormat dsFormat;
        extendedFlags,            // bool extendedFlags
    };

    // Imageless color attachment resolve test
    return new BaseTestCase(testCtx, "color_resolve", parameters);
}

tcu::TestNode *imagelessDepthStencilResolveTests(tcu::TestContext &testCtx, bool extendedFlags)
{
    TestParameters parameters = {
        TEST_TYPE_DEPTH_STENCIL_RESOLVE, //  TestType testType;
        VK_FORMAT_R8G8B8A8_UNORM,        //  VkFormat colorFormat;
        VK_FORMAT_D24_UNORM_S8_UINT,     //  VkFormat dsFormat;
        extendedFlags,                   // bool extendedFlags
    };

    // Imageless color and depth/stencil attachment resolve test
    return new BaseTestCase(testCtx, "depth_stencil_resolve", parameters);
}

tcu::TestNode *imagelessMultisubpass(tcu::TestContext &testCtx, bool extendedFlags)
{
    TestParameters parameters = {
        TEST_TYPE_MULTISUBPASS,   //  TestType testType;
        VK_FORMAT_R8G8B8A8_UNORM, //  VkFormat colorFormat;
        VK_FORMAT_UNDEFINED,      //  VkFormat dsFormat;
        extendedFlags,            // bool extendedFlags
    };

    // Multi-subpass test
    return new BaseTestCase(testCtx, "multisubpass", parameters);
}

tcu::TestNode *imagelessDifferentAttachments(tcu::TestContext &testCtx, bool extendedFlags)
{
    TestParameters parameters = {
        TEST_TYPE_DIFFERENT_ATTACHMENTS, //  TestType testType;
        VK_FORMAT_R8G8B8A8_UNORM,        //  VkFormat colorFormat;
        VK_FORMAT_UNDEFINED,             //  VkFormat dsFormat;
        extendedFlags,                   // bool extendedFlags
    };

    // Different attachments in multiple render passes
    return new BaseTestCase(testCtx, "different_attachments", parameters);
}

#ifndef CTS_USES_VULKANSC
tcu::TestNode *imagelessMultisampledRenderToSingleSampled(tcu::TestContext &testCtx, bool extendedFlags)
{
    TestParameters parameters = {
        TEST_TYPE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED, //  TestType testType;
        VK_FORMAT_R8G8B8A8_UNORM,                        //  VkFormat colorFormat;
        VK_FORMAT_UNDEFINED,                             //  VkFormat dsFormat;
        extendedFlags,                                   // bool extendedFlags
    };

    return new BaseTestCase(testCtx, "multisampled_render_to_single_sampled", parameters);
}
#endif

} // namespace

tcu::TestCaseGroup *createTests(tcu::TestContext &testCtx, const std::string &name)
{
    de::MovePtr<tcu::TestCaseGroup> imagelessFramebufferGroup(new tcu::TestCaseGroup(testCtx, name.c_str()));

    for (const auto extendedFlags : {false, true})
    {
        const char *flagsName = extendedFlags ? "extended_flags" : "none";
        de::MovePtr<tcu::TestCaseGroup> flagsGroup(new tcu::TestCaseGroup(testCtx, flagsName));

        flagsGroup->addChild(imagelessColorTests(testCtx, extendedFlags));        // Color only test
        flagsGroup->addChild(imagelessDepthStencilTests(testCtx, extendedFlags)); // Color and depth/stencil test
        flagsGroup->addChild(imagelessColorResolveTests(testCtx, extendedFlags)); // Color and color resolve test
        flagsGroup->addChild(imagelessDepthStencilResolveTests(
            testCtx,
            extendedFlags)); // Color, depth and depth resolve test (interaction with VK_KHR_depth_stencil_resolve)
        flagsGroup->addChild(imagelessMultisubpass(testCtx, extendedFlags)); // Multi-subpass test
        flagsGroup->addChild(
            imagelessDifferentAttachments(testCtx, extendedFlags)); // Different attachments in multiple render passes
#ifndef CTS_USES_VULKANSC
        flagsGroup->addChild(imagelessMultisampledRenderToSingleSampled(testCtx, extendedFlags));
#endif

        imagelessFramebufferGroup->addChild(flagsGroup.release());
    }

    return imagelessFramebufferGroup.release();
}

} // namespace vkt::imageless
