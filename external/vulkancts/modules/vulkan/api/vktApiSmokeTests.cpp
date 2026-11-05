/*-------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2015 Google Inc.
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
 * \brief Simple Smoke Tests
 *//*--------------------------------------------------------------------*/

#include "vktApiTests.hpp"

#include "vktTestCaseUtil.hpp"

#include "vkDefs.hpp"
#include "vkPlatform.hpp"
#include "vkStrUtil.hpp"
#include "vkRef.hpp"
#include "vkRefUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkMemUtil.hpp"
#include "vkDeviceUtil.hpp"
#include "vkPrograms.hpp"
#include "vkTypeUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkBarrierUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkImageWithMemory.hpp"

#include "tcuTestLog.hpp"
#include "tcuFormatUtil.hpp"
#include "tcuTextureUtil.hpp"
#include "tcuImageCompare.hpp"

#include "rrRenderer.hpp"

#include "deUniquePtr.hpp"
#include <cstring>

namespace vkt
{
namespace api
{

namespace
{

using namespace vk;
using de::UniquePtr;
using std::vector;
using tcu::TestLog;

tcu::TestStatus createSamplerTest(Context &context)
{
    const VkDevice vkDevice   = context.getDevice();
    const DeviceInterface &vk = context.getDeviceInterface();

    {
        const struct VkSamplerCreateInfo samplerInfo = {
            VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,   // sType
            nullptr,                                 // pNext
            0u,                                      // flags
            VK_FILTER_NEAREST,                       // magFilter
            VK_FILTER_NEAREST,                       // minFilter
            VK_SAMPLER_MIPMAP_MODE_NEAREST,          // mipmapMode
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   // addressModeU
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   // addressModeV
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   // addressModeW
            0.0f,                                    // mipLodBias
            VK_FALSE,                                // anisotropyEnable
            1.0f,                                    // maxAnisotropy
            false,                                   // compareEnable
            VK_COMPARE_OP_ALWAYS,                    // compareOp
            0.0f,                                    // minLod
            0.0f,                                    // maxLod
            VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, // borderColor
            VK_FALSE,                                // unnormalizedCoords
        };

        Move<VkSampler> tmpSampler = createSampler(vk, vkDevice, &samplerInfo);
        Move<VkSampler> tmp2Sampler;

        tmp2Sampler = tmpSampler;

        const Unique<VkSampler> sampler(tmp2Sampler);
    }

    return tcu::TestStatus::pass("Creating sampler succeeded");
}

void createShaderProgs(SourceCollections &dst)
{
    dst.glslSources.add("test") << glu::VertexSource("#version 310 es\n"
                                                     "layout(location = 0) in highp vec4 a_position;\n"
                                                     "void main (void) { gl_Position = a_position; }\n");
}

tcu::TestStatus createShaderModuleTest(Context &context)
{
    const VkDevice vkDevice   = context.getDevice();
    const DeviceInterface &vk = context.getDeviceInterface();
    const Unique<VkShaderModule> shader(createShaderModule(vk, vkDevice, context.getBinaryCollection().get("test"), 0));

    return tcu::TestStatus::pass("Creating shader module succeeded");
}

void createTriangleAsmProgs(SourceCollections &dst)
{
    dst.spirvAsmSources.add("vert") << "         OpCapability Shader\n"
                                       "%1 =     OpExtInstImport \"GLSL.std.450\"\n"
                                       "         OpMemoryModel Logical GLSL450\n"
                                       "         OpEntryPoint Vertex %4 \"main\" %10 %12 %16 %17\n"
                                       "         OpSource ESSL 300\n"
                                       "         OpName %4 \"main\"\n"
                                       "         OpName %10 \"gl_Position\"\n"
                                       "         OpName %12 \"a_position\"\n"
                                       "         OpName %16 \"gl_VertexIndex\"\n"
                                       "         OpName %17 \"gl_InstanceIndex\"\n"
                                       "         OpDecorate %10 BuiltIn Position\n"
                                       "         OpDecorate %12 Location 0\n"
                                       "         OpDecorate %16 BuiltIn VertexIndex\n"
                                       "         OpDecorate %17 BuiltIn InstanceIndex\n"
                                       "%2 =     OpTypeVoid\n"
                                       "%3 =     OpTypeFunction %2\n"
                                       "%7 =     OpTypeFloat 32\n"
                                       "%8 =     OpTypeVector %7 4\n"
                                       "%9 =     OpTypePointer Output %8\n"
                                       "%10 =     OpVariable %9 Output\n"
                                       "%11 =     OpTypePointer Input %8\n"
                                       "%12 =     OpVariable %11 Input\n"
                                       "%14 =     OpTypeInt 32 1\n"
                                       "%15 =     OpTypePointer Input %14\n"
                                       "%16 =     OpVariable %15 Input\n"
                                       "%17 =     OpVariable %15 Input\n"
                                       "%4 =     OpFunction %2 None %3\n"
                                       "%5 =     OpLabel\n"
                                       "%13 =     OpLoad %8 %12\n"
                                       "         OpStore %10 %13\n"
                                       "         OpBranch %6\n"
                                       "%6 =     OpLabel\n"
                                       "         OpReturn\n"
                                       "         OpFunctionEnd\n";
    dst.spirvAsmSources.add("frag") << "        OpCapability Shader\n"
                                       "%1 =    OpExtInstImport \"GLSL.std.450\"\n"
                                       "        OpMemoryModel Logical GLSL450\n"
                                       "        OpEntryPoint Fragment %4 \"main\" %10\n"
                                       "        OpExecutionMode %4 OriginUpperLeft\n"
                                       "        OpSource ESSL 300\n"
                                       "        OpName %4 \"main\"\n"
                                       "        OpName %10 \"o_color\"\n"
                                       "        OpDecorate %10 RelaxedPrecision\n"
                                       "        OpDecorate %10 Location 0\n"
                                       "%2 =    OpTypeVoid\n"
                                       "%3 =    OpTypeFunction %2\n"
                                       "%7 =    OpTypeFloat 32\n"
                                       "%8 =    OpTypeVector %7 4\n"
                                       "%9 =    OpTypePointer Output %8\n"
                                       "%10 =    OpVariable %9 Output\n"
                                       "%11 =    OpConstant %7 1065353216\n"
                                       "%12 =    OpConstant %7 0\n"
                                       "%13 =    OpConstantComposite %8 %11 %12 %11 %11\n"
                                       "%4 =    OpFunction %2 None %3\n"
                                       "%5 =    OpLabel\n"
                                       "        OpStore %10 %13\n"
                                       "        OpBranch %6\n"
                                       "%6 =    OpLabel\n"
                                       "        OpReturn\n"
                                       "        OpFunctionEnd\n";
}

void createTriangleProgs(SourceCollections &dst)
{
    dst.glslSources.add("vert") << glu::VertexSource("#version 310 es\n"
                                                     "layout(location = 0) in highp vec4 a_position;\n"
                                                     "void main (void) { gl_Position = a_position; }\n");
    dst.glslSources.add("frag") << glu::FragmentSource("#version 310 es\n"
                                                       "layout(location = 0) out lowp vec4 o_color;\n"
                                                       "void main (void) { o_color = vec4(1.0, 0.0, 1.0, 1.0); }\n");
}

void createProgsNoOpName(SourceCollections &dst)
{
    dst.spirvAsmSources.add("vert") << "OpCapability Shader\n"
                                       "%1 = OpExtInstImport \"GLSL.std.450\"\n"
                                       "OpMemoryModel Logical GLSL450\n"
                                       "OpEntryPoint Vertex %4 \"main\" %20 %22 %26\n"
                                       "OpSource ESSL 310\n"
                                       "OpMemberDecorate %18 0 BuiltIn Position\n"
                                       "OpMemberDecorate %18 1 BuiltIn PointSize\n"
                                       "OpDecorate %18 Block\n"
                                       "OpDecorate %22 Location 0\n"
                                       "OpDecorate %26 Location 2\n"
                                       "%2 = OpTypeVoid\n"
                                       "%3 = OpTypeFunction %2\n"
                                       "%6 = OpTypeFloat 32\n"
                                       "%7 = OpTypeVector %6 4\n"
                                       "%8 = OpTypeStruct %7\n"
                                       "%9 = OpTypePointer Function %8\n"
                                       "%11 = OpTypeInt 32 1\n"
                                       "%12 = OpConstant %11 0\n"
                                       "%13 = OpConstant %6 1\n"
                                       "%14 = OpConstant %6 0\n"
                                       "%15 = OpConstantComposite %7 %13 %14 %13 %13\n"
                                       "%16 = OpTypePointer Function %7\n"
                                       "%18 = OpTypeStruct %7 %6\n"
                                       "%19 = OpTypePointer Output %18\n"
                                       "%20 = OpVariable %19 Output\n"
                                       "%21 = OpTypePointer Input %7\n"
                                       "%22 = OpVariable %21 Input\n"
                                       "%24 = OpTypePointer Output %7\n"
                                       "%26 = OpVariable %24 Output\n"
                                       "%4 = OpFunction %2 None %3\n"
                                       "%5 = OpLabel\n"
                                       "%10 = OpVariable %9 Function\n"
                                       "%17 = OpAccessChain %16 %10 %12\n"
                                       "OpStore %17 %15\n"
                                       "%23 = OpLoad %7 %22\n"
                                       "%25 = OpAccessChain %24 %20 %12\n"
                                       "OpStore %25 %23\n"
                                       "%27 = OpAccessChain %16 %10 %12\n"
                                       "%28 = OpLoad %7 %27\n"
                                       "OpStore %26 %28\n"
                                       "OpReturn\n"
                                       "OpFunctionEnd\n";
    dst.spirvAsmSources.add("frag") << "OpCapability Shader\n"
                                       "%1 = OpExtInstImport \"GLSL.std.450\"\n"
                                       "OpMemoryModel Logical GLSL450\n"
                                       "OpEntryPoint Fragment %4 \"main\" %9 %11\n"
                                       "OpExecutionMode %4 OriginUpperLeft\n"
                                       "OpSource ESSL 310\n"
                                       "OpDecorate %9 RelaxedPrecision\n"
                                       "OpDecorate %9 Location 0\n"
                                       "OpDecorate %11 Location 2\n"
                                       "%2 = OpTypeVoid\n"
                                       "%3 = OpTypeFunction %2\n"
                                       "%6 = OpTypeFloat 32\n"
                                       "%7 = OpTypeVector %6 4\n"
                                       "%8 = OpTypePointer Output %7\n"
                                       "%9 = OpVariable %8 Output\n"
                                       "%10 = OpTypePointer Input %7\n"
                                       "%11 = OpVariable %10 Input\n"
                                       "%4 = OpFunction %2 None %3\n"
                                       "%5 = OpLabel\n"
                                       "%12 = OpLoad %7 %11\n"
                                       "OpStore %9 %12\n"
                                       "OpReturn\n"
                                       "OpFunctionEnd\n";
}

class RefVertexShader : public rr::VertexShader
{
public:
    RefVertexShader(void) : rr::VertexShader(1, 0)
    {
        m_inputs[0].type = rr::GENERICVECTYPE_FLOAT;
    }

    virtual ~RefVertexShader()
    {
    }

    void shadeVertices(const rr::VertexAttrib *inputs, rr::VertexPacket *const *packets, const int numPackets) const
    {
        for (int packetNdx = 0; packetNdx < numPackets; ++packetNdx)
        {
            packets[packetNdx]->position =
                rr::readVertexAttribFloat(inputs[0], packets[packetNdx]->instanceNdx, packets[packetNdx]->vertexNdx);
        }
    }
};

class RefFragmentShader : public rr::FragmentShader
{
public:
    RefFragmentShader(void) : rr::FragmentShader(0, 1)
    {
        m_outputs[0].type = rr::GENERICVECTYPE_FLOAT;
    }

    virtual ~RefFragmentShader()
    {
    }

    void shadeFragments(rr::FragmentPacket *, const int numPackets, const rr::FragmentShadingContext &context) const
    {
        for (int packetNdx = 0; packetNdx < numPackets; ++packetNdx)
        {
            for (int fragNdx = 0; fragNdx < rr::NUM_FRAGMENTS_PER_PACKET; ++fragNdx)
            {
                rr::writeFragmentOutput(context, packetNdx, fragNdx, 0, tcu::Vec4(1.0f, 0.0f, 1.0f, 1.0f));
            }
        }
    }
};

void renderReferenceTriangle(const tcu::PixelBufferAccess &dst, const tcu::Vec4 (&vertices)[3], const int subpixelBits)
{
    const RefVertexShader vertShader;
    const RefFragmentShader fragShader;
    const rr::Program program(&vertShader, &fragShader);
    const rr::MultisamplePixelBufferAccess colorBuffer = rr::MultisamplePixelBufferAccess::fromSinglesampleAccess(dst);
    const rr::RenderTarget renderTarget(colorBuffer);
    const rr::RenderState renderState((rr::ViewportState(colorBuffer)), subpixelBits,
                                      rr::VIEWPORTORIENTATION_UPPER_LEFT);
    const rr::Renderer renderer;
    const rr::VertexAttrib vertexAttribs[] = {
        rr::VertexAttrib(rr::VERTEXATTRIBTYPE_FLOAT, 4, sizeof(tcu::Vec4), 0, vertices[0].getPtr())};

    renderer.draw(rr::DrawCommand(renderState, renderTarget, program, DE_LENGTH_OF_ARRAY(vertexAttribs),
                                  &vertexAttribs[0],
                                  rr::PrimitiveList(rr::PRIMITIVETYPE_TRIANGLES, DE_LENGTH_OF_ARRAY(vertices), 0)));
}

tcu::TestStatus renderTriangleTest(Context &context)
{
    const VkDevice vkDevice         = context.getDevice();
    const DeviceInterface &vk       = context.getDeviceInterface();
    const VkQueue queue             = context.getUniversalQueue();
    const uint32_t queueFamilyIndex = context.getUniversalQueueFamilyIndex();
    SimpleAllocator memAlloc(
        vk, vkDevice, getPhysicalDeviceMemoryProperties(context.getInstanceInterface(), context.getPhysicalDevice()));
    const tcu::IVec2 renderSize(256, 256);
    const VkFormat colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    const tcu::Vec4 clearColor(0.125f, 0.25f, 0.75f, 1.0f);

    const tcu::Vec4 vertices[] = {tcu::Vec4(-0.5f, -0.5f, 0.0f, 1.0f), tcu::Vec4(+0.5f, -0.5f, 0.0f, 1.0f),
                                  tcu::Vec4(0.0f, +0.5f, 0.0f, 1.0f)};

    const VkBufferCreateInfo vertexBufferParams{
        VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // sType
        nullptr,                              // pNext
        0u,                                   // flags
        (VkDeviceSize)sizeof(vertices),       // size
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,    // usage
        VK_SHARING_MODE_EXCLUSIVE,            // sharingMode
        1u,                                   // queueFamilyIndexCount
        &queueFamilyIndex,                    // pQueueFamilyIndices
    };
    const Unique<VkBuffer> vertexBuffer(createBuffer(vk, vkDevice, &vertexBufferParams));
    auto memoryReq                        = getBufferMemoryRequirements(vk, vkDevice, *vertexBuffer);
    VkDeviceSize vertexBufferMemoryOffset = memoryReq.alignment;
    memoryReq.size += vertexBufferMemoryOffset; // alocate size + req.align to exercise non-zero offsets
    const UniquePtr<Allocation> vertexBufferMemory(memAlloc.allocate(memoryReq, MemoryRequirement::HostVisible));

    VK_CHECK(vk.bindBufferMemory(vkDevice, *vertexBuffer, vertexBufferMemory->getMemory(),
                                 vertexBufferMemory->getOffset() + vertexBufferMemoryOffset));

    const VkDeviceSize imageSizeBytes              = (VkDeviceSize)(sizeof(uint32_t) * renderSize.x() * renderSize.y());
    const VkBufferCreateInfo readImageBufferParams = {
        VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // sType
        nullptr,                              // pNext
        (VkBufferCreateFlags)0u,              // flags
        imageSizeBytes,                       // size
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,     // usage
        VK_SHARING_MODE_EXCLUSIVE,            // sharingMode
        1u,                                   // queueFamilyIndexCount
        &queueFamilyIndex,                    // pQueueFamilyIndices
    };
    const Unique<VkBuffer> readImageBuffer(createBuffer(vk, vkDevice, &readImageBufferParams));
    memoryReq                                = getBufferMemoryRequirements(vk, vkDevice, *readImageBuffer);
    VkDeviceSize readImageBufferMemoryOffset = memoryReq.alignment;
    memoryReq.size += readImageBufferMemoryOffset; // alocate size + req.align to exercise non-zero offsets
    const UniquePtr<Allocation> readImageBufferMemory(memAlloc.allocate(memoryReq, MemoryRequirement::HostVisible));

    VK_CHECK(vk.bindBufferMemory(vkDevice, *readImageBuffer, readImageBufferMemory->getMemory(),
                                 readImageBufferMemory->getOffset() + readImageBufferMemoryOffset));

    const VkImageCreateInfo imageParams = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,                                   // sType
        nullptr,                                                               // pNext
        0u,                                                                    // flags
        VK_IMAGE_TYPE_2D,                                                      // imageType
        VK_FORMAT_R8G8B8A8_UNORM,                                              // format
        {(uint32_t)renderSize.x(), (uint32_t)renderSize.y(), 1},               // extent
        1u,                                                                    // mipLevels
        1u,                                                                    // arraySize
        VK_SAMPLE_COUNT_1_BIT,                                                 // samples
        VK_IMAGE_TILING_OPTIMAL,                                               // tiling
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, // usage
        VK_SHARING_MODE_EXCLUSIVE,                                             // sharingMode
        1u,                                                                    // queueFamilyIndexCount
        &queueFamilyIndex,                                                     // pQueueFamilyIndices
        VK_IMAGE_LAYOUT_UNDEFINED,                                             // initialLayout
    };

    const Unique<VkImage> image(createImage(vk, vkDevice, &imageParams));
    memoryReq                      = getImageMemoryRequirements(vk, vkDevice, *image);
    VkDeviceSize imageMemoryOffset = memoryReq.alignment;
    memoryReq.size += imageMemoryOffset; // alocate size + req.align to exercise non-zero offsets
    const UniquePtr<Allocation> imageMemory(memAlloc.allocate(memoryReq, MemoryRequirement::Any));

    VK_CHECK(
        vk.bindImageMemory(vkDevice, *image, imageMemory->getMemory(), imageMemory->getOffset() + imageMemoryOffset));

    const Unique<VkRenderPass> renderPass(makeRenderPass(vk, vkDevice, VK_FORMAT_R8G8B8A8_UNORM));

    const VkImageViewCreateInfo colorAttViewParams = {
        VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,                                                         // sType
        nullptr,                                                                                          // pNext
        0u,                                                                                               // flags
        *image,                                                                                           // image
        VK_IMAGE_VIEW_TYPE_2D,                                                                            // viewType
        VK_FORMAT_R8G8B8A8_UNORM,                                                                         // format
        {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_A}, // components
        {
            VK_IMAGE_ASPECT_COLOR_BIT, // aspectMask
            0u,                        // baseMipLevel
            1u,                        // levelCount
            0u,                        // baseArrayLayer
            1u,                        // layerCount
        },                             // subresourceRange
    };
    const Unique<VkImageView> colorAttView(createImageView(vk, vkDevice, &colorAttViewParams));

    // Pipeline layout
    const VkPipelineLayoutCreateInfo pipelineLayoutParams = {
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, // sType
        nullptr,                                       // pNext
        (vk::VkPipelineLayoutCreateFlags)0,
        0u,      // setLayoutCount
        nullptr, // pSetLayouts
        0u,      // pushConstantRangeCount
        nullptr, // pPushConstantRanges
    };
    const Unique<VkPipelineLayout> pipelineLayout(createPipelineLayout(vk, vkDevice, &pipelineLayoutParams));

    // Shaders
    const Unique<VkShaderModule> vertShaderModule(
        createShaderModule(vk, vkDevice, context.getBinaryCollection().get("vert"), 0));
    const Unique<VkShaderModule> fragShaderModule(
        createShaderModule(vk, vkDevice, context.getBinaryCollection().get("frag"), 0));

    // Pipeline
    const std::vector<VkViewport> viewports(1, makeViewport(renderSize));
    const std::vector<VkRect2D> scissors(1, makeRect2D(renderSize));

    const Unique<VkPipeline> pipeline(
        makeGraphicsPipeline(vk,                // const DeviceInterface&            vk
                             vkDevice,          // const VkDevice                    device
                             *pipelineLayout,   // const VkPipelineLayout            pipelineLayout
                             *vertShaderModule, // const VkShaderModule              vertexShaderModule
                             VK_NULL_HANDLE,    // const VkShaderModule              tessellationControlModule
                             VK_NULL_HANDLE,    // const VkShaderModule              tessellationEvalModule
                             VK_NULL_HANDLE,    // const VkShaderModule              geometryShaderModule
                             *fragShaderModule, // const VkShaderModule              fragmentShaderModule
                             *renderPass,       // const VkRenderPass                renderPass
                             viewports,         // const std::vector<VkViewport>&    viewports
                             scissors));        // const std::vector<VkRect2D>&      scissors

    // Framebuffer
    const VkFramebufferCreateInfo framebufferParams = {
        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, // sType
        nullptr,                                   // pNext
        0u,                                        // flags
        *renderPass,                               // renderPass
        1u,                                        // attachmentCount
        &*colorAttView,                            // pAttachments
        (uint32_t)renderSize.x(),                  // width
        (uint32_t)renderSize.y(),                  // height
        1u,                                        // layers
    };
    const Unique<VkFramebuffer> framebuffer(createFramebuffer(vk, vkDevice, &framebufferParams));

    const VkCommandPoolCreateInfo cmdPoolParams = {
        VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,      // sType
        nullptr,                                         // pNext
        VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, // flags
        queueFamilyIndex,                                // queueFamilyIndex
    };
    const Unique<VkCommandPool> cmdPool(createCommandPool(vk, vkDevice, &cmdPoolParams));

    // Command buffer
    const VkCommandBufferAllocateInfo cmdBufParams = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, // sType
        nullptr,                                        // pNext
        *cmdPool,                                       // pool
        VK_COMMAND_BUFFER_LEVEL_PRIMARY,                // level
        1u,                                             // bufferCount
    };
    const Unique<VkCommandBuffer> cmdBuf(allocateCommandBuffer(vk, vkDevice, &cmdBufParams));

    // Record commands
    beginCommandBuffer(vk, *cmdBuf);

    {
        const VkMemoryBarrier vertFlushBarrier = {
            VK_STRUCTURE_TYPE_MEMORY_BARRIER,    // sType
            nullptr,                             // pNext
            VK_ACCESS_HOST_WRITE_BIT,            // srcAccessMask
            VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, // dstAccessMask
        };
        const VkImageMemoryBarrier colorAttBarrier = {
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,                                       // sType
            nullptr,                                                                      // pNext
            0u,                                                                           // srcAccessMask
            (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT), // dstAccessMask
            VK_IMAGE_LAYOUT_UNDEFINED,                                                    // oldLayout
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,                                     // newLayout
            queueFamilyIndex,                                                             // srcQueueFamilyIndex
            queueFamilyIndex,                                                             // dstQueueFamilyIndex
            *image,                                                                       // image
            {
                VK_IMAGE_ASPECT_COLOR_BIT, // aspectMask
                0u,                        // baseMipLevel
                1u,                        // levelCount
                0u,                        // baseArrayLayer
                1u,                        // layerCount
            }                              // subresourceRange
        };
        vk.cmdPipelineBarrier(*cmdBuf, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                              (VkDependencyFlags)0, 1, &vertFlushBarrier, 0, nullptr, 1, &colorAttBarrier);
    }

    beginRenderPass(vk, *cmdBuf, *renderPass, *framebuffer, makeRect2D(0, 0, renderSize.x(), renderSize.y()),
                    clearColor);

    vk.cmdBindPipeline(*cmdBuf, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);
    {
        const VkDeviceSize bindingOffset = 0;
        vk.cmdBindVertexBuffers(*cmdBuf, 0u, 1u, &vertexBuffer.get(), &bindingOffset);
    }
    vk.cmdDraw(*cmdBuf, 3u, 1u, 0u, 0u);
    endRenderPass(vk, *cmdBuf);
    copyImageToBuffer(vk, *cmdBuf, *image, *readImageBuffer, renderSize);
    endCommandBuffer(vk, *cmdBuf);

    // Upload vertex data
    std::memcpy((int8_t *)vertexBufferMemory->getHostPtr() + vertexBufferMemoryOffset, &vertices[0], sizeof(vertices));
    flushAlloc(vk, vkDevice, *vertexBufferMemory);

    // Submit & wait for completion
    submitCommandsAndWait(vk, vkDevice, queue, cmdBuf.get());

    // Read results, render reference, compare
    {
        const tcu::TextureFormat tcuFormat = vk::mapVkFormat(colorFormat);
        const tcu::ConstPixelBufferAccess resultAccess(tcuFormat, renderSize.x(), renderSize.y(), 1,
                                                       (int8_t *)readImageBufferMemory->getHostPtr() +
                                                           readImageBufferMemoryOffset);

        invalidateAlloc(vk, vkDevice, *readImageBufferMemory);

        {
            tcu::TextureLevel refImage(tcuFormat, renderSize.x(), renderSize.y());
            const tcu::UVec4 threshold(0u);
            const tcu::IVec3 posDeviation(1, 1, 0);

            tcu::clear(refImage.getAccess(), clearColor);
            renderReferenceTriangle(refImage.getAccess(), vertices,
                                    context.getDeviceProperties().limits.subPixelPrecisionBits);

            if (tcu::intThresholdPositionDeviationCompare(context.getTestContext().getLog(), "ComparisonResult",
                                                          "Image comparison result", refImage.getAccess(), resultAccess,
                                                          threshold, posDeviation, false, tcu::COMPARE_LOG_RESULT))
                return tcu::TestStatus::pass("Rendering succeeded");
            else
                return tcu::TestStatus::fail("Image comparison failed");
        }
    }

    return tcu::TestStatus::pass("Rendering succeeded");
}

struct VoidVulkanStruct
{
    VkStructureType sType;
    const void *pNext;
};

tcu::TestStatus renderTriangleUnusedResolveAttachmentTest(Context &context)
{
    const VkDevice vkDevice         = context.getDevice();
    const DeviceInterface &vk       = context.getDeviceInterface();
    const VkQueue queue             = context.getUniversalQueue();
    const uint32_t queueFamilyIndex = context.getUniversalQueueFamilyIndex();
    SimpleAllocator memAlloc(
        vk, vkDevice, getPhysicalDeviceMemoryProperties(context.getInstanceInterface(), context.getPhysicalDevice()));
    const tcu::IVec2 renderSize(256, 256);
    const VkFormat colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    const tcu::Vec4 clearColor(0.125f, 0.25f, 0.75f, 1.0f);

    const tcu::Vec4 vertices[] = {tcu::Vec4(-0.5f, -0.5f, 0.0f, 1.0f), tcu::Vec4(+0.5f, -0.5f, 0.0f, 1.0f),
                                  tcu::Vec4(0.0f, +0.5f, 0.0f, 1.0f)};

    const VkBufferCreateInfo vertexBufferParams = {
        VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // sType
        nullptr,                              // pNext
        0u,                                   // flags
        (VkDeviceSize)sizeof(vertices),       // size
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,    // usage
        VK_SHARING_MODE_EXCLUSIVE,            // sharingMode
        1u,                                   // queueFamilyIndexCount
        &queueFamilyIndex,                    // pQueueFamilyIndices
    };
    const Unique<VkBuffer> vertexBuffer(createBuffer(vk, vkDevice, &vertexBufferParams));
    const UniquePtr<Allocation> vertexBufferMemory(
        memAlloc.allocate(getBufferMemoryRequirements(vk, vkDevice, *vertexBuffer), MemoryRequirement::HostVisible));

    VK_CHECK(
        vk.bindBufferMemory(vkDevice, *vertexBuffer, vertexBufferMemory->getMemory(), vertexBufferMemory->getOffset()));

    const VkDeviceSize imageSizeBytes              = (VkDeviceSize)(sizeof(uint32_t) * renderSize.x() * renderSize.y());
    const VkBufferCreateInfo readImageBufferParams = {
        VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // sType
        nullptr,                              // pNext
        (VkBufferCreateFlags)0u,              // flags
        imageSizeBytes,                       // size
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,     // usage
        VK_SHARING_MODE_EXCLUSIVE,            // sharingMode
        1u,                                   // queueFamilyIndexCount
        &queueFamilyIndex,                    // pQueueFamilyIndices
    };
    const Unique<VkBuffer> readImageBuffer(createBuffer(vk, vkDevice, &readImageBufferParams));
    const UniquePtr<Allocation> readImageBufferMemory(
        memAlloc.allocate(getBufferMemoryRequirements(vk, vkDevice, *readImageBuffer), MemoryRequirement::HostVisible));

    VK_CHECK(vk.bindBufferMemory(vkDevice, *readImageBuffer, readImageBufferMemory->getMemory(),
                                 readImageBufferMemory->getOffset()));

    const VkImageCreateInfo imageParams = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,                                   // sType
        nullptr,                                                               // pNext
        0u,                                                                    // flags
        VK_IMAGE_TYPE_2D,                                                      // imageType
        VK_FORMAT_R8G8B8A8_UNORM,                                              // format
        {(uint32_t)renderSize.x(), (uint32_t)renderSize.y(), 1},               // extent
        1u,                                                                    // mipLevels
        1u,                                                                    // arraySize
        VK_SAMPLE_COUNT_1_BIT,                                                 // samples
        VK_IMAGE_TILING_OPTIMAL,                                               // tiling
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, // usage
        VK_SHARING_MODE_EXCLUSIVE,                                             // sharingMode
        1u,                                                                    // queueFamilyIndexCount
        &queueFamilyIndex,                                                     // pQueueFamilyIndices
        VK_IMAGE_LAYOUT_UNDEFINED,                                             // initialLayout
    };

    const Unique<VkImage> image(createImage(vk, vkDevice, &imageParams));
    const UniquePtr<Allocation> imageMemory(
        memAlloc.allocate(getImageMemoryRequirements(vk, vkDevice, *image), MemoryRequirement::Any));

    VK_CHECK(vk.bindImageMemory(vkDevice, *image, imageMemory->getMemory(), imageMemory->getOffset()));

    const VkAttachmentDescription colorAttDesc = {
        0u,                                       // flags
        VK_FORMAT_R8G8B8A8_UNORM,                 // format
        VK_SAMPLE_COUNT_1_BIT,                    // samples
        VK_ATTACHMENT_LOAD_OP_CLEAR,              // loadOp
        VK_ATTACHMENT_STORE_OP_STORE,             // storeOp
        VK_ATTACHMENT_LOAD_OP_DONT_CARE,          // stencilLoadOp
        VK_ATTACHMENT_STORE_OP_DONT_CARE,         // stencilStoreOp
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // initialLayout
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // finalLayout
    };
    const VkAttachmentReference colorAttRef = {
        0u,                                       // attachment
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // layout
    };
    const VkAttachmentReference resolveAttRef = {VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_GENERAL};
    const VkSubpassDescription subpassDesc    = {
        (VkSubpassDescriptionFlags)0u,   // flags
        VK_PIPELINE_BIND_POINT_GRAPHICS, // pipelineBindPoint
        0u,                              // inputAttachmentCount
        nullptr,                         // pInputAttachments
        1u,                              // colorAttachmentCount
        &colorAttRef,                    // pColorAttachments
        &resolveAttRef,                  // pResolveAttachments
        nullptr,                         // depthStencilAttachment
        0u,                              // preserveAttachmentCount
        nullptr,                         // pPreserveAttachments
    };
    const VkRenderPassCreateInfo renderPassParams = {
        VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, // sType
        nullptr,                                   // pNext
        0u,                                        // flags
        1u,                                        // attachmentCount
        &colorAttDesc,                             // pAttachments
        1u,                                        // subpassCount
        &subpassDesc,                              // pSubpasses
        0u,                                        // dependencyCount
        nullptr,                                   // pDependencies
    };
    const Unique<VkRenderPass> renderPass(createRenderPass(vk, vkDevice, &renderPassParams));

    const VkImageViewCreateInfo colorAttViewParams = {
        VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,                                                         // sType
        nullptr,                                                                                          // pNext
        0u,                                                                                               // flags
        *image,                                                                                           // image
        VK_IMAGE_VIEW_TYPE_2D,                                                                            // viewType
        VK_FORMAT_R8G8B8A8_UNORM,                                                                         // format
        {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_A}, // components
        {
            VK_IMAGE_ASPECT_COLOR_BIT, // aspectMask
            0u,                        // baseMipLevel
            1u,                        // levelCount
            0u,                        // baseArrayLayer
            1u,                        // layerCount
        },                             // subresourceRange
    };
    const Unique<VkImageView> colorAttView(createImageView(vk, vkDevice, &colorAttViewParams));

    // Pipeline layout
    const VkPipelineLayoutCreateInfo pipelineLayoutParams = {
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, // sType
        nullptr,                                       // pNext
        (vk::VkPipelineLayoutCreateFlags)0,
        0u,      // setLayoutCount
        nullptr, // pSetLayouts
        0u,      // pushConstantRangeCount
        nullptr, // pPushConstantRanges
    };
    const Unique<VkPipelineLayout> pipelineLayout(createPipelineLayout(vk, vkDevice, &pipelineLayoutParams));

    // Shaders
    const Unique<VkShaderModule> vertShaderModule(
        createShaderModule(vk, vkDevice, context.getBinaryCollection().get("vert"), 0));
    const Unique<VkShaderModule> fragShaderModule(
        createShaderModule(vk, vkDevice, context.getBinaryCollection().get("frag"), 0));

    // Pipeline
    const std::vector<VkViewport> viewports(1, makeViewport(renderSize));
    const std::vector<VkRect2D> scissors(1, makeRect2D(renderSize));

    const Unique<VkPipeline> pipeline(
        makeGraphicsPipeline(vk,                // const DeviceInterface&            vk
                             vkDevice,          // const VkDevice                    device
                             *pipelineLayout,   // const VkPipelineLayout            pipelineLayout
                             *vertShaderModule, // const VkShaderModule              vertexShaderModule
                             VK_NULL_HANDLE,    // const VkShaderModule              tessellationControlShaderModule
                             VK_NULL_HANDLE,    // const VkShaderModule              tessellationEvalShaderModule
                             VK_NULL_HANDLE,    // const VkShaderModule              geometryShaderModule
                             *fragShaderModule, // const VkShaderModule              fragmentShaderModule
                             *renderPass,       // const VkRenderPass                renderPass
                             viewports,         // const std::vector<VkViewport>&    viewports
                             scissors));        // const std::vector<VkRect2D>&      scissors

    // Framebuffer
    const VkFramebufferCreateInfo framebufferParams = {
        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, // sType
        nullptr,                                   // pNext
        0u,                                        // flags
        *renderPass,                               // renderPass
        1u,                                        // attachmentCount
        &*colorAttView,                            // pAttachments
        (uint32_t)renderSize.x(),                  // width
        (uint32_t)renderSize.y(),                  // height
        1u,                                        // layers
    };
    const Unique<VkFramebuffer> framebuffer(createFramebuffer(vk, vkDevice, &framebufferParams));

    const VkCommandPoolCreateInfo cmdPoolParams = {
        VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,      // sType
        nullptr,                                         // pNext
        VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, // flags
        queueFamilyIndex,                                // queueFamilyIndex
    };
    const Unique<VkCommandPool> cmdPool(createCommandPool(vk, vkDevice, &cmdPoolParams));

    // Command buffer
    const VkCommandBufferAllocateInfo cmdBufParams = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, // sType
        nullptr,                                        // pNext
        *cmdPool,                                       // pool
        VK_COMMAND_BUFFER_LEVEL_PRIMARY,                // level
        1u,                                             // bufferCount
    };
    const Unique<VkCommandBuffer> cmdBuf(allocateCommandBuffer(vk, vkDevice, &cmdBufParams));

    // Record commands
    beginCommandBuffer(vk, *cmdBuf);

    {
        const VkMemoryBarrier vertFlushBarrier = {
            VK_STRUCTURE_TYPE_MEMORY_BARRIER,    // sType
            nullptr,                             // pNext
            VK_ACCESS_HOST_WRITE_BIT,            // srcAccessMask
            VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, // dstAccessMask
        };
        const VkImageMemoryBarrier colorAttBarrier = {
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,                                       // sType
            nullptr,                                                                      // pNext
            0u,                                                                           // srcAccessMask
            (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT), // dstAccessMask
            VK_IMAGE_LAYOUT_UNDEFINED,                                                    // oldLayout
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,                                     // newLayout
            queueFamilyIndex,                                                             // srcQueueFamilyIndex
            queueFamilyIndex,                                                             // dstQueueFamilyIndex
            *image,                                                                       // image
            {
                VK_IMAGE_ASPECT_COLOR_BIT, // aspectMask
                0u,                        // baseMipLevel
                1u,                        // levelCount
                0u,                        // baseArrayLayer
                1u,                        // layerCount
            }                              // subresourceRange
        };
        vk.cmdPipelineBarrier(*cmdBuf, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                              (VkDependencyFlags)0, 1, &vertFlushBarrier, 0, nullptr, 1, &colorAttBarrier);
    }

    beginRenderPass(vk, *cmdBuf, *renderPass, *framebuffer, makeRect2D(0, 0, renderSize.x(), renderSize.y()),
                    clearColor);

    vk.cmdBindPipeline(*cmdBuf, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipeline);
    {
        const VkDeviceSize bindingOffset = 0;
        vk.cmdBindVertexBuffers(*cmdBuf, 0u, 1u, &vertexBuffer.get(), &bindingOffset);
    }
    vk.cmdDraw(*cmdBuf, 3u, 1u, 0u, 0u);
    endRenderPass(vk, *cmdBuf);
    copyImageToBuffer(vk, *cmdBuf, *image, *readImageBuffer, renderSize);
    endCommandBuffer(vk, *cmdBuf);

    // Upload vertex data
    std::memcpy(vertexBufferMemory->getHostPtr(), &vertices[0], sizeof(vertices));
    flushAlloc(vk, vkDevice, *vertexBufferMemory);

    // Submit & wait for completion
    submitCommandsAndWait(vk, vkDevice, queue, cmdBuf.get());

    // Read results, render reference, compare
    {
        const tcu::TextureFormat tcuFormat = vk::mapVkFormat(colorFormat);
        const tcu::ConstPixelBufferAccess resultAccess(tcuFormat, renderSize.x(), renderSize.y(), 1,
                                                       readImageBufferMemory->getHostPtr());

        invalidateAlloc(vk, vkDevice, *readImageBufferMemory);

        {
            tcu::TextureLevel refImage(tcuFormat, renderSize.x(), renderSize.y());
            const tcu::UVec4 threshold(0u);
            const tcu::IVec3 posDeviation(1, 1, 0);

            tcu::clear(refImage.getAccess(), clearColor);
            renderReferenceTriangle(refImage.getAccess(), vertices,
                                    context.getDeviceProperties().limits.subPixelPrecisionBits);

            if (tcu::intThresholdPositionDeviationCompare(context.getTestContext().getLog(), "ComparisonResult",
                                                          "Image comparison result", refImage.getAccess(), resultAccess,
                                                          threshold, posDeviation, false, tcu::COMPARE_LOG_RESULT))
                return tcu::TestStatus::pass("Rendering succeeded");
            else
                return tcu::TestStatus::fail("Image comparison failed");
        }
    }

    return tcu::TestStatus::pass("Rendering succeeded");
}

// Smoke tests that need no graphics queue.
struct NonGraphicsSmokeConfig
{
    bool transferWork; //!< produce the data with a copy instead of a dispatch
};

constexpr uint32_t NON_GRAPHICS_SMOKE_IMAGE_SIZE  = 32u;
constexpr uint32_t NON_GRAPHICS_SMOKE_VALUE_COUNT = NON_GRAPHICS_SMOKE_IMAGE_SIZE * NON_GRAPHICS_SMOKE_IMAGE_SIZE;
constexpr uint32_t NON_GRAPHICS_SMOKE_LOCAL_SIZE  = 64u;

void initNonGraphicsSmokeShaders(SourceCollections &dst, NonGraphicsSmokeConfig config)
{
    if (config.transferWork)
        return;

    std::ostringstream comp;
    comp << "#version 450\n"
         << "layout(local_size_x = " << NON_GRAPHICS_SMOKE_LOCAL_SIZE << ") in;\n"
         << "layout(set = 0, binding = 0, std430) writeonly buffer Out { uint v[]; } outBuffer;\n"
         << "void main (void)\n"
         << "{\n"
         << "    outBuffer.v[gl_GlobalInvocationID.x] = gl_GlobalInvocationID.x + 1u;\n"
         << "}\n";
    dst.glslSources.add("comp") << glu::ComputeSource(comp.str());
}

void checkNonGraphicsSmokeSupport(Context &, NonGraphicsSmokeConfig)
{
    // nothing optional is used
}

// Copies are whole subresource at offset (0,0,0), so minImageTransferGranularity holds on every family.
tcu::TestStatus nonGraphicsSmokeTest(Context &context, const QueueData &queueData, NonGraphicsSmokeConfig config)
{
    const DeviceInterface &vk     = context.getDeviceInterface();
    const VkDevice device         = context.getDevice();
    Allocator &allocator          = context.getDefaultAllocator();
    const VkDeviceSize bufferSize = NON_GRAPHICS_SMOKE_VALUE_COUNT * sizeof(uint32_t);

    vector<uint32_t> expected(NON_GRAPHICS_SMOKE_VALUE_COUNT);
    for (uint32_t ndx = 0; ndx < NON_GRAPHICS_SMOKE_VALUE_COUNT; ++ndx)
        expected[ndx] = ndx + 1u;

    const BufferWithMemory workBuffer(vk, device, allocator,
                                      makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                           VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                                           VK_BUFFER_USAGE_TRANSFER_SRC_BIT),
                                      MemoryRequirement::Any);
    const BufferWithMemory resultBuffer(vk, device, allocator,
                                        makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT),
                                        MemoryRequirement::HostVisible);

    const VkImageCreateInfo imageParams = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,                                // VkStructureType sType;
        nullptr,                                                            // const void* pNext;
        0u,                                                                 // VkImageCreateFlags flags;
        VK_IMAGE_TYPE_2D,                                                   // VkImageType imageType;
        VK_FORMAT_R8G8B8A8_UNORM,                                           // VkFormat format;
        {NON_GRAPHICS_SMOKE_IMAGE_SIZE, NON_GRAPHICS_SMOKE_IMAGE_SIZE, 1u}, // VkExtent3D extent;
        1u,                                                                 // uint32_t mipLevels;
        1u,                                                                 // uint32_t arrayLayers;
        VK_SAMPLE_COUNT_1_BIT,                                              // VkSampleCountFlagBits samples;
        VK_IMAGE_TILING_OPTIMAL,                                            // VkImageTiling tiling;
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,  // VkImageUsageFlags usage;
        VK_SHARING_MODE_EXCLUSIVE,                                          // VkSharingMode sharingMode;
        0u,                                                                 // uint32_t queueFamilyIndexCount;
        nullptr,                                                            // const uint32_t* pQueueFamilyIndices;
        VK_IMAGE_LAYOUT_UNDEFINED,                                          // VkImageLayout initialLayout;
    };
    const ImageWithMemory image(vk, device, allocator, imageParams, MemoryRequirement::Any);

    // compute flavour only, but must outlive the command buffer
    Move<VkDescriptorSetLayout> setLayout;
    Move<VkDescriptorPool> descriptorPool;
    Move<VkDescriptorSet> descriptorSet;
    Move<VkPipelineLayout> pipelineLayout;
    Move<VkShaderModule> shaderModule;
    Move<VkPipeline> pipeline;

    if (!config.transferWork)
    {
        setLayout = DescriptorSetLayoutBuilder()
                        .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
                        .build(vk, device);
        descriptorPool = DescriptorPoolBuilder()
                             .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
                             .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
        descriptorSet                                  = makeDescriptorSet(vk, device, *descriptorPool, *setLayout);
        const VkDescriptorBufferInfo bufferDescription = makeDescriptorBufferInfo(*workBuffer, 0ull, bufferSize);
        DescriptorSetUpdateBuilder()
            .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufferDescription)
            .update(vk, device);

        pipelineLayout = makePipelineLayout(vk, device, *setLayout);
        shaderModule   = createShaderModule(vk, device, context.getBinaryCollection().get("comp"), 0u);
        pipeline       = makeComputePipeline(vk, device, *pipelineLayout, *shaderModule);
    }

    const Unique<VkCommandPool> cmdPool(makeCommandPool(vk, device, queueData.familyIndex));
    const Unique<VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    beginCommandBuffer(vk, *cmdBuffer);

    if (config.transferWork)
        vk.cmdUpdateBuffer(*cmdBuffer, *workBuffer, 0ull, bufferSize, expected.data());
    else
    {
        vk.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
        vk.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipelineLayout, 0u, 1u,
                                 &descriptorSet.get(), 0u, nullptr);
        vk.cmdDispatch(*cmdBuffer, NON_GRAPHICS_SMOKE_VALUE_COUNT / NON_GRAPHICS_SMOKE_LOCAL_SIZE, 1u, 1u);
    }

    const VkPipelineStageFlags workStage =
        (config.transferWork ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    const VkAccessFlags workAccess = (config.transferWork ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_SHADER_WRITE_BIT);
    const VkImageSubresourceRange subresourceRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const VkBufferImageCopy copyRegion =
        makeBufferImageCopy(imageParams.extent, makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u));

    // work buffer -> image
    {
        const VkBufferMemoryBarrier bufferBarrier =
            makeBufferMemoryBarrier(workAccess, VK_ACCESS_TRANSFER_READ_BIT, *workBuffer, 0ull, bufferSize);
        const VkImageMemoryBarrier imageBarrier =
            makeImageMemoryBarrier(0u, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, *image, subresourceRange);
        vk.cmdPipelineBarrier(*cmdBuffer, workStage, VK_PIPELINE_STAGE_TRANSFER_BIT, (VkDependencyFlags)0u, 0u, nullptr,
                              1u, &bufferBarrier, 1u, &imageBarrier);
        vk.cmdCopyBufferToImage(*cmdBuffer, *workBuffer, *image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &copyRegion);
    }

    // image -> result buffer
    {
        const VkImageMemoryBarrier imageBarrier = makeImageMemoryBarrier(
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *image, subresourceRange);
        vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                              (VkDependencyFlags)0u, 0u, nullptr, 0u, nullptr, 1u, &imageBarrier);
        vk.cmdCopyImageToBuffer(*cmdBuffer, *image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *resultBuffer, 1u,
                                &copyRegion);

        const VkBufferMemoryBarrier bufferBarrier = makeBufferMemoryBarrier(
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, *resultBuffer, 0ull, bufferSize);
        vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                              (VkDependencyFlags)0u, 0u, nullptr, 1u, &bufferBarrier, 0u, nullptr);
    }

    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queueData.handle, *cmdBuffer);
    invalidateAlloc(vk, device, resultBuffer.getAllocation());

    const uint32_t *result = static_cast<const uint32_t *>(resultBuffer.getAllocation().getHostPtr());
    for (uint32_t ndx = 0; ndx < NON_GRAPHICS_SMOKE_VALUE_COUNT; ++ndx)
        if (result[ndx] != expected[ndx])
        {
            context.getTestContext().getLog() << TestLog::Message << "Unexpected value at index " << ndx << ", got "
                                              << result[ndx] << ", expected " << expected[ndx] << TestLog::EndMessage;
            return tcu::TestStatus::fail("Unexpected value in the result buffer");
        }

    return tcu::TestStatus::pass("Pass");
}

} // namespace

tcu::TestCaseGroup *createSmokeTests(tcu::TestContext &testCtx)
{
    de::MovePtr<tcu::TestCaseGroup> smokeTests(new tcu::TestCaseGroup(testCtx, "smoke"));

    addFunctionCase(smokeTests.get(), "create_sampler", createSamplerTest);
    addFunctionCaseWithPrograms(smokeTests.get(), "create_shader", createShaderProgs, createShaderModuleTest);
    addFunctionCaseWithPrograms(smokeTests.get(), "triangle", createTriangleProgs, renderTriangleTest);
    addFunctionCaseWithPrograms(smokeTests.get(), "asm_triangle", createTriangleAsmProgs, renderTriangleTest);
    addFunctionCaseWithPrograms(smokeTests.get(), "asm_triangle_no_opname", createProgsNoOpName, renderTriangleTest);
    addFunctionCaseWithPrograms(smokeTests.get(), "unused_resolve_attachment", createTriangleProgs,
                                renderTriangleUnusedResolveAttachmentTest);

    addFunctionCaseWithProgramsMultiQueue(smokeTests.get(), "compute", COMPUTE_QUEUE, checkNonGraphicsSmokeSupport,
                                          initNonGraphicsSmokeShaders, nonGraphicsSmokeTest,
                                          NonGraphicsSmokeConfig{false});
    addFunctionCaseMultiQueue(smokeTests.get(), "transfer", TRANSFER_QUEUE, checkNonGraphicsSmokeSupport,
                              nonGraphicsSmokeTest, NonGraphicsSmokeConfig{true});

    return smokeTests.release();
}

} // namespace api
} // namespace vkt
