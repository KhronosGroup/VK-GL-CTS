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
 * \brief Shader Object tests writing rasterization built-ins in non-last pre-rasterization stages
 *//*--------------------------------------------------------------------*/

#include "vktShaderObjectNonLastStageBuiltinTests.hpp"
#include "vktShaderObjectCreateUtil.hpp"
#include "vktTestCaseUtil.hpp"
#include "vktTestGroupUtil.hpp"

#include "vkBarrierUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkPrograms.hpp"
#include "vkQueryUtil.hpp"
#include "vkShaderObjectUtil.hpp"
#include "vkTypeUtil.hpp"

#include "tcuImageCompare.hpp"
#include "tcuTestLog.hpp"
#include "tcuTexture.hpp"
#include "tcuTextureUtil.hpp"

#include "deSTLUtil.hpp"

#include <algorithm>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace vkt
{
namespace ShaderObject
{

namespace
{

using namespace vk;

// TEST MECHANISM:
//
// Unlinked shader objects are compiled without knowing which stage will follow them, so a vertex or tessellation
// evaluation shader cannot know if it will be the last pre-rasterization stage. These tests make a stage that is not
// the last pre-rasterization stage write Layer, ViewportIndex and PrimitiveShadingRateKHR (and, in the
// "clip_cull_point_size" and "all" variants, ClipDistance, CullDistance and PointSize). Only the values written by the
// last pre-rasterization stage matter, and the built-ins take their default values if the last stage does not write
// them. Implementations could get this wrong in several ways: using the values from the earlier stage, crashing while
// lowering those outputs to memory for the next stage, or placing them in slots that collide with generic varyings.
//
// - Stage combinations (the "non-last" stage is the one writing built-ins while not being the last stage):
//   - vert_tesc: vert (non-last) -> tesc -> tese (last).
//   - vert_geom: vert (non-last) -> geom (last).
//   - tese_geom: vert -> tesc -> tese (non-last) -> geom (last).
//   - vert_geom_then_vert: the same unlinked vert shader object is used in two draws, first as vert (non-last) ->
//     geom (last) and then as the last stage in vert -> frag. Each draw covers one half of the framebuffer.
//
// - Built-in values (layer and viewport index use 3 layers or 3 viewports, so all values are distinguishable):
//     non-last stage: Layer = 1, ViewportIndex = 1, PrimitiveShadingRate = 2x2, ClipDistance = CullDistance = -1.0
//     last stage:     Layer = 2, ViewportIndex = 2, PrimitiveShadingRate = 2x1, ClipDistance = CullDistance = +1.0
//     defaults:       Layer = 0, ViewportIndex = 0, PrimitiveShadingRate = 1x1, no clipping or culling
//   The tessellation evaluation shader cannot write PrimitiveShadingRateKHR, so it never does.
//
// - Generic varyings: the first stage writes flat varyings at non-contiguous locations with distinct values that
//   cannot be confused with the built-in values, and every other stage passes them through:
//     layout (location=0) flat vec3  = (1000, 1001, 1002)
//     layout (location=1) flat ivec3 = (1010, 1011, 1012)
//     layout (location=3) flat vec3  = (1030, 1031, 1032)
//
// - The fragment shader copies each varying to its own R32G32B32A32_SFLOAT color attachment as (v, 1), and writes
//   (gl_ShadingRateEXT, 1, 0, 1) to a fourth one (0 instead of the rate if the case does not use shading rates). Alpha
//   is always 1, like in the clear color, which keeps the logged images opaque. The primitive shading rate is used
//   through combinerOps = {REPLACE, KEEP} with a 1x1 pipeline rate.
//
// - Each draw is a quad covering the whole viewport (or half of it, in vert_geom_then_vert), so the expected result
//   is the varying values in the chosen layer and viewport, and opaque black (the clear color) everywhere else. A
//   leaked clip or cull distance removes the quad entirely. All values are small integers, so the comparison is exact.
//
// - Variants:
//   - Built-ins: layer, viewport_index, primitive_shading_rate, clip_cull_point_size (clip and cull distances, and the
//     point size from the vertex shader), or all of them. Unlike "all", clip_cull_point_size does not depend on
//     fragment shading rate or multiple viewport support.
//   - last_writes: the last stage writes its own values; last_omits: it does not write them (defaults expected).
//   - unlinked or linked shader objects. Unlinked shaders are created with every supported next stage in nextStage.
//     vert_geom_then_vert is only unlinked, since linked shaders must be bound together.

enum class Builtins
{
    LAYER = 0,
    VIEWPORT_INDEX,
    PRIMITIVE_SHADING_RATE,
    CLIP_CULL_POINT_SIZE,
    ALL,
};

enum class Stages
{
    VERT_TESC = 0,
    VERT_GEOM,
    TESE_GEOM,
    VERT_GEOM_THEN_VERT,
};

constexpr uint32_t kViewportSize         = 16u; // Each viewport is a square of this size.
constexpr uint32_t kMultiCount           = 3u;  // Number of layers or viewports, when used.
constexpr uint32_t kColorAttachmentCount = 4u;
constexpr VkFormat kColorFormat          = VK_FORMAT_R32G32B32A32_SFLOAT;

// Layer and viewport index values.
constexpr int kNonLastIndex = 1;
constexpr int kLastIndex    = 2;

// Shading rate values, as encoded by gl_ShadingRateEXT.
constexpr int kRate1x1       = 0;
constexpr int kNonLastRate   = 5; // 2x2: gl_ShadingRateFlag2VerticalPixelsEXT | gl_ShadingRateFlag2HorizontalPixelsEXT
constexpr int kLastRate      = 4; // 2x1: gl_ShadingRateFlag2HorizontalPixelsEXT
const char *kNonLastRateGlsl = "(gl_ShadingRateFlag2VerticalPixelsEXT | gl_ShadingRateFlag2HorizontalPixelsEXT)";
const char *kLastRateGlsl    = "gl_ShadingRateFlag2HorizontalPixelsEXT";
constexpr float kNonLastClip = -1.0f;
constexpr float kLastClip    = 1.0f;
constexpr float kPointSize   = 1.0f; // Triangles are drawn, so this has no visible effect.

struct Varying
{
    uint32_t location;
    const char *type;
};

// One color attachment per varying, in this order, plus the shading rate attachment.
constexpr uint32_t kVaryingComponents = 3u;

constexpr Varying kVaryings[] = {
    {0u, "vec3"},
    {1u, "ivec3"},
    {3u, "vec3"},
};

static_assert(de::arrayLength(kVaryings) + 1u == kColorAttachmentCount, "Unexpected color attachment count");

int getVaryingValue(uint32_t location, uint32_t component)
{
    return 1000 + static_cast<int>(location * 10u + component);
}

bool canWriteShadingRate(VkShaderStageFlagBits stage)
{
    return (stage == VK_SHADER_STAGE_VERTEX_BIT || stage == VK_SHADER_STAGE_GEOMETRY_BIT);
}

// Role of each stage regarding the built-ins.
enum class Role
{
    NONE = 0, // Does not write built-ins (other than the position).
    NON_LAST, // Writes built-ins while not being the last pre-rasterization stage.
    LAST,     // Last pre-rasterization stage, which may write built-ins depending on the case.
};

struct Params
{
    Builtins builtins; // Built-ins written by the non-last stage (and by the last one if lastWrites is true).
    Stages stages;     // Stage combination, which determines the non-last and last pre-rasterization stages.
    bool lastWrites;   // The last stage writes its own built-in values. If false, the defaults are expected.
    bool linked;       // Create the shaders with VK_SHADER_CREATE_LINK_STAGE_BIT_EXT, together in one call.

    bool hasTessellation() const
    {
        return (stages == Stages::VERT_TESC || stages == Stages::TESE_GEOM);
    }

    bool hasGeometry() const
    {
        return (stages != Stages::VERT_TESC);
    }

    bool twoRoles() const
    {
        return (stages == Stages::VERT_GEOM_THEN_VERT);
    }

    VkShaderStageFlagBits getNonLastStage() const
    {
        return ((stages == Stages::TESE_GEOM) ? VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT :
                                                VK_SHADER_STAGE_VERTEX_BIT);
    }

    VkShaderStageFlagBits getLastStage() const
    {
        return (hasGeometry() ? VK_SHADER_STAGE_GEOMETRY_BIT : VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT);
    }

    Role getRole(VkShaderStageFlagBits stage) const
    {
        return ((stage == getNonLastStage()) ? Role::NON_LAST : (stage == getLastStage()) ? Role::LAST : Role::NONE);
    }

    // Returns true if the stage writes built-ins in this case.
    bool writesBuiltins(VkShaderStageFlagBits stage) const
    {
        const auto role = getRole(stage);
        return (role == Role::NON_LAST || (role == Role::LAST && lastWrites));
    }

    bool usesLayer() const
    {
        return (builtins == Builtins::LAYER || builtins == Builtins::ALL);
    }

    bool usesViewportIndex() const
    {
        return (builtins == Builtins::VIEWPORT_INDEX || builtins == Builtins::ALL);
    }

    bool usesShadingRate() const
    {
        return (builtins == Builtins::PRIMITIVE_SHADING_RATE || builtins == Builtins::ALL);
    }

    bool usesClipCull() const
    {
        return (builtins == Builtins::CLIP_CULL_POINT_SIZE || builtins == Builtins::ALL);
    }

    uint32_t getLayerCount() const
    {
        return (usesLayer() ? kMultiCount : 1u);
    }

    uint32_t getViewportCount() const
    {
        return (usesViewportIndex() ? kMultiCount : 1u);
    }

    // Vertex and tessellation evaluation shaders writing Layer or ViewportIndex need separate SPIR-V versions. See
    // initPrograms.
    bool needsVersionedSpirv(VkShaderStageFlagBits stage) const
    {
        const bool vertOrTese =
            (stage == VK_SHADER_STAGE_VERTEX_BIT || stage == VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT);
        return (vertOrTese && writesBuiltins(stage) && (usesLayer() || usesViewportIndex()));
    }

    std::vector<VkShaderStageFlagBits> getShaderStages() const
    {
        std::vector<VkShaderStageFlagBits> shaderStages{VK_SHADER_STAGE_VERTEX_BIT};
        if (hasTessellation())
        {
            shaderStages.push_back(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT);
            shaderStages.push_back(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT);
        }
        if (hasGeometry())
            shaderStages.push_back(VK_SHADER_STAGE_GEOMETRY_BIT);
        shaderStages.push_back(VK_SHADER_STAGE_FRAGMENT_BIT);
        return shaderStages;
    }

    // Index of the stage in getShaderStages(), if the stage is used.
    std::optional<size_t> getStageIndex(VkShaderStageFlagBits stage) const
    {
        const auto shaderStages = getShaderStages();
        const auto itr          = std::find(shaderStages.begin(), shaderStages.end(), stage);
        return ((itr == shaderStages.end()) ? std::nullopt :
                                              std::optional<size_t>(std::distance(shaderStages.begin(), itr)));
    }

    VkPrimitiveTopology getTopology() const
    {
        return (hasTessellation() ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
    }
};

using ParamsPtr = std::shared_ptr<const Params>;

std::string getProgramName(const Params &params, VkShaderStageFlagBits stage, bool vk12Support)
{
    std::string name = getShaderName(stage);
    if (params.needsVersionedSpirv(stage))
        name += (vk12Support ? "-spv15" : "-spv10");
    return name;
}

// The vertex shader draws a unit quad from (0,0) to (1,1), which is scaled and moved to normalized device coordinates
// with these values. For example, scale (2,2) and offset (-1,-1) cover the whole viewport.
struct PushConstants
{
    tcu::Vec2 scale;
    tcu::Vec2 offset;
};

// Draws to record and the built-in values each one should end up with.
struct DrawInfo
{
    PushConstants quad;
    bool allStages; // False: draw only with vert and frag (second draw in vert_geom_then_vert).
    int layer;
    int viewportIndex;
    int shadingRate;
};

std::vector<DrawInfo> getDraws(const Params &params)
{
    const bool lastWritesRate = (params.lastWrites && canWriteShadingRate(params.getLastStage()));

    DrawInfo allStagesDraw;
    allStagesDraw.quad          = PushConstants{tcu::Vec2(2.0f, 2.0f), tcu::Vec2(-1.0f, -1.0f)}; // Whole viewport.
    allStagesDraw.allStages     = true;
    allStagesDraw.layer         = ((params.usesLayer() && params.lastWrites) ? kLastIndex : 0);
    allStagesDraw.viewportIndex = ((params.usesViewportIndex() && params.lastWrites) ? kLastIndex : 0);
    allStagesDraw.shadingRate   = ((params.usesShadingRate() && lastWritesRate) ? kLastRate : kRate1x1);

    std::vector<DrawInfo> draws;

    if (params.twoRoles())
    {
        // Left half with all stages, right half with the vertex shader as the last stage.
        allStagesDraw.quad = PushConstants{tcu::Vec2(1.0f, 2.0f), tcu::Vec2(-1.0f, -1.0f)};
        draws.push_back(allStagesDraw);

        DrawInfo vertDraw;
        vertDraw.quad          = PushConstants{tcu::Vec2(1.0f, 2.0f), tcu::Vec2(0.0f, -1.0f)};
        vertDraw.allStages     = false;
        vertDraw.layer         = (params.usesLayer() ? kNonLastIndex : 0);
        vertDraw.viewportIndex = (params.usesViewportIndex() ? kNonLastIndex : 0);
        vertDraw.shadingRate   = (params.usesShadingRate() ? kNonLastRate : kRate1x1);
        draws.push_back(vertDraw);
    }
    else
        draws.push_back(allStagesDraw);

    return draws;
}

void checkSupport(Context &context, ParamsPtr params)
{
    context.requireDeviceFunctionality("VK_EXT_shader_object");

    if (params->hasTessellation())
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_TESSELLATION_SHADER);

    if (params->hasGeometry())
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_GEOMETRY_SHADER);

    // The non-last stage is always a vertex or tessellation evaluation shader, which needs special support to write
    // Layer or ViewportIndex. See initPrograms for the reason to check the API version.
    if (params->usesLayer() || params->usesViewportIndex())
    {
        if (context.contextSupports(ApiVersion(0u, 1u, 2u, 0u)))
        {
            const auto &vk12Features = context.getDeviceVulkan12Features();

            if (params->usesLayer() && !vk12Features.shaderOutputLayer)
                TCU_THROW(NotSupportedError, "shaderOutputLayer not supported");

            if (params->usesViewportIndex() && !vk12Features.shaderOutputViewportIndex)
                TCU_THROW(NotSupportedError, "shaderOutputViewportIndex not supported");
        }
        else
            context.requireDeviceFunctionality("VK_EXT_shader_viewport_index_layer");
    }

    if (params->usesViewportIndex())
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_MULTI_VIEWPORT);

    if (params->usesShadingRate())
    {
        context.requireDeviceFunctionality("VK_KHR_fragment_shading_rate");

        if (!context.getFragmentShadingRateFeatures().primitiveFragmentShadingRate)
            TCU_THROW(NotSupportedError, "primitiveFragmentShadingRate not supported");

        // This applies to any stage writing PrimitiveShadingRateKHR, not only the last one.
        if (params->usesViewportIndex() &&
            !context.getFragmentShadingRateProperties().primitiveFragmentShadingRateWithMultipleViewports)
            TCU_THROW(NotSupportedError, "primitiveFragmentShadingRateWithMultipleViewports not supported");
    }

    if (params->usesClipCull())
    {
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SHADER_CLIP_DISTANCE);
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SHADER_CULL_DISTANCE);
    }
}

// Shader header: version, extensions and redeclared built-ins.
void addHeader(std::ostream &src, const Params &params, VkShaderStageFlagBits stage)
{
    const bool writes   = params.writesBuiltins(stage);
    const bool vertTese = (stage == VK_SHADER_STAGE_VERTEX_BIT || stage == VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT);

    src << "#version 460\n";

    if (writes && vertTese && (params.usesLayer() || params.usesViewportIndex()))
        src << "#extension GL_ARB_shader_viewport_layer_array : require\n";

    if (params.usesShadingRate() && ((writes && canWriteShadingRate(stage)) || stage == VK_SHADER_STAGE_FRAGMENT_BIT))
        src << "#extension GL_EXT_fragment_shading_rate : require\n";

    if (writes && params.usesClipCull())
        src << "out float gl_ClipDistance[1];\n"
            << "out float gl_CullDistance[1];\n";
}

// Built-in writes for one vertex, if the stage writes them.
void addBuiltinWrites(std::ostream &src, const Params &params, VkShaderStageFlagBits stage, const std::string &indent)
{
    if (params.writesBuiltins(stage))
    {
        const bool isLast = (params.getRole(stage) == Role::LAST);

        if (params.usesLayer())
            src << indent << "gl_Layer = " << (isLast ? kLastIndex : kNonLastIndex) << ";\n";

        if (params.usesViewportIndex())
            src << indent << "gl_ViewportIndex = " << (isLast ? kLastIndex : kNonLastIndex) << ";\n";

        if (params.usesShadingRate() && canWriteShadingRate(stage))
            src << indent << "gl_PrimitiveShadingRateEXT = " << (isLast ? kLastRateGlsl : kNonLastRateGlsl) << ";\n";

        if (params.usesClipCull())
        {
            const float distance = (isLast ? kLastClip : kNonLastClip);
            src << indent << "gl_ClipDistance[0] = " << distance << ";\n"
                << indent << "gl_CullDistance[0] = " << distance << ";\n";

            if (!isLast && stage == VK_SHADER_STAGE_VERTEX_BIT)
                src << indent << "gl_PointSize = " << kPointSize << ";\n";
        }
    }
}

// Generic varying declarations for the given stage.
void addVaryingDecls(std::ostream &src, VkShaderStageFlagBits stage)
{
    const bool hasInputs  = (stage != VK_SHADER_STAGE_VERTEX_BIT);
    const bool hasOutputs = (stage != VK_SHADER_STAGE_FRAGMENT_BIT);

    // Inputs are arrays in every stage except the fragment shader, and outputs are only arrays in the tessellation
    // control shader.
    const bool arrayedInputs  = (hasInputs && stage != VK_SHADER_STAGE_FRAGMENT_BIT);
    const bool arrayedOutputs = (stage == VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT);

    // Fragment shader inputs need to be flat (some of them are integers), and so are the outputs of any stage that
    // can feed the fragment shader. The tessellation control shader cannot, and it does not use flat outputs.
    const bool flatInputs  = !arrayedInputs;
    const bool flatOutputs = (hasOutputs && !arrayedOutputs);

    for (const auto &varying : kVaryings)
    {
        if (hasInputs)
            src << "layout (location=" << varying.location << ") " << (flatInputs ? "flat " : "") << "in "
                << varying.type << " inV" << varying.location << (arrayedInputs ? "[]" : "") << ";\n";

        if (hasOutputs)
            src << "layout (location=" << varying.location << ") " << (flatOutputs ? "flat " : "") << "out "
                << varying.type << " outV" << varying.location << (arrayedOutputs ? "[]" : "") << ";\n";
    }
}

void addSource(SourceCollections &programCollection, const Params &params, VkShaderStageFlagBits stage,
               const std::string &src)
{
    const auto name     = getShaderName(stage);
    const auto glslType = getGluShaderType(stage);

    if (params.needsVersionedSpirv(stage))
    {
        // A SPIR-V 1.0 module writing Layer or ViewportIndex from these stages uses the ShaderViewportIndexLayerEXT
        // capability, which is only enabled by the VK_EXT_shader_viewport_index_layer extension. In Vulkan 1.2+, that
        // extension was promoted to core and CTS enables the shaderOutputLayer and shaderOutputViewportIndex features
        // instead, which enable the ShaderLayer and ShaderViewportIndex capabilities, used by SPIR-V 1.5 modules. A
        // SPIR-V 1.5 module cannot be used in a Vulkan 1.0 or 1.1 context, and a SPIR-V 1.0 module would use a
        // capability that is not enabled in a Vulkan 1.2+ context, so we need both versions and choose at runtime.
        // See also vktDynamicRenderingUnusedAttachmentsTests.cpp.
        const ShaderBuildOptions spv15Opts(programCollection.usedVulkanVersion, SPIRV_VERSION_1_5, 0u, false);

        programCollection.glslSources.add(name + "-spv10") << glu::ShaderSource(glslType, src);
        programCollection.glslSources.add(name + "-spv15") << glu::ShaderSource(glslType, src) << spv15Opts;
    }
    else
        programCollection.glslSources.add(name) << glu::ShaderSource(glslType, src);
}

void initPrograms(SourceCollections &programCollection, ParamsPtr params)
{
    // Vertex shader: generates a unit quad as a triangle strip or a patch, and places it with the push constants.
    {
        const auto stage = VK_SHADER_STAGE_VERTEX_BIT;
        std::ostringstream vert;
        addHeader(vert, *params, stage);
        addVaryingDecls(vert, stage);
        vert << "layout (push_constant, std430) uniform PushConstantBlock { vec2 scale; vec2 offset; } pc;\n"
             << "void main (void) {\n"
             << "    // Unit quad corners: (0,0), (1,0), (0,1), (1,1).\n"
             << "    const vec2 corner = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));\n"
             << "    gl_Position = vec4(corner * pc.scale + pc.offset, 0.0, 1.0);\n";
        for (const auto &varying : kVaryings)
        {
            vert << "    outV" << varying.location << " = " << varying.type << "(";
            for (uint32_t i = 0u; i < kVaryingComponents; ++i)
                vert << ((i > 0u) ? ", " : "") << getVaryingValue(varying.location, i);
            vert << ");\n";
        }
        addBuiltinWrites(vert, *params, stage, "    ");
        vert << "}\n";
        addSource(programCollection, *params, stage, vert.str());
    }

    if (params->hasTessellation())
    {
        {
            const auto stage = VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT;
            std::ostringstream tesc;
            addHeader(tesc, *params, stage);
            addVaryingDecls(tesc, stage);
            tesc << "layout (vertices=4) out;\n"
                 << "void main (void) {\n"
                 << "    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;\n";
            for (const auto &varying : kVaryings)
                tesc << "    outV" << varying.location << "[gl_InvocationID] = inV" << varying.location
                     << "[gl_InvocationID];\n";
            tesc << "    if (gl_InvocationID == 0) {\n"
                 << "        gl_TessLevelInner[0] = 1.0;\n"
                 << "        gl_TessLevelInner[1] = 1.0;\n"
                 << "        gl_TessLevelOuter[0] = 1.0;\n"
                 << "        gl_TessLevelOuter[1] = 1.0;\n"
                 << "        gl_TessLevelOuter[2] = 1.0;\n"
                 << "        gl_TessLevelOuter[3] = 1.0;\n"
                 << "    }\n"
                 << "}\n";
            addSource(programCollection, *params, stage, tesc.str());
        }
        {
            // Control points are the quad corners in triangle strip order: (0,0), (1,0), (0,1), (1,1).
            const auto stage = VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
            std::ostringstream tese;
            addHeader(tese, *params, stage);
            addVaryingDecls(tese, stage);
            tese << "layout (quads, equal_spacing, ccw) in;\n"
                 << "void main (void) {\n"
                 << "    // Bilinear interpolation of the corners. With tessellation levels of 1, this only\n"
                 << "    // generates the corners themselves, so it works as a passthrough.\n"
                 << "    const vec4 edge0 = mix(gl_in[0].gl_Position, gl_in[1].gl_Position, gl_TessCoord.x);\n"
                 << "    const vec4 edge1 = mix(gl_in[2].gl_Position, gl_in[3].gl_Position, gl_TessCoord.x);\n"
                 << "    gl_Position = mix(edge0, edge1, gl_TessCoord.y);\n";
            for (const auto &varying : kVaryings)
                tese << "    outV" << varying.location << " = inV" << varying.location << "[0];\n";
            addBuiltinWrites(tese, *params, stage, "    ");
            tese << "}\n";
            addSource(programCollection, *params, stage, tese.str());
        }
    }

    if (params->hasGeometry())
    {
        const auto stage = VK_SHADER_STAGE_GEOMETRY_BIT;
        std::ostringstream geom;
        addHeader(geom, *params, stage);
        addVaryingDecls(geom, stage);
        geom << "layout (triangles) in;\n"
             << "layout (triangle_strip, max_vertices=3) out;\n"
             << "void main (void) {\n"
             << "    for (int i = 0; i < 3; ++i) {\n"
             << "        gl_Position = gl_in[i].gl_Position;\n";
        for (const auto &varying : kVaryings)
            geom << "        outV" << varying.location << " = inV" << varying.location << "[i];\n";
        addBuiltinWrites(geom, *params, stage, "        ");
        geom << "        EmitVertex();\n"
             << "    }\n"
             << "    EndPrimitive();\n"
             << "}\n";
        addSource(programCollection, *params, stage, geom.str());
    }

    {
        const auto stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        std::ostringstream frag;
        addHeader(frag, *params, stage);
        addVaryingDecls(frag, stage);
        for (uint32_t i = 0u; i < kColorAttachmentCount; ++i)
            frag << "layout (location=" << i << ") out vec4 color" << i << ";\n";
        frag << "void main (void) {\n";
        for (size_t i = 0; i < de::arrayLength(kVaryings); ++i)
        {
            const auto &varying = kVaryings[i];
            frag << "    color" << i << " = vec4(vec3(inV" << varying.location << "), 1.0);\n";
        }
        frag << "    color" << (kColorAttachmentCount - 1u) << " = vec4("
             << (params->usesShadingRate() ? "float(gl_ShadingRateEXT)" : "0.0") << ", 1.0, 0.0, 1.0);\n"
             << "}\n";
        addSource(programCollection, *params, stage, frag.str());
    }
}

// Expected color for the given attachment in a pixel covered by the given draw.
tcu::Vec4 getCoveredColor(uint32_t attachmentIdx, const DrawInfo &draw)
{
    if (attachmentIdx < de::arrayLength(kVaryings))
    {
        const auto location = kVaryings[attachmentIdx].location;
        tcu::Vec4 color(1.0f);
        for (uint32_t i = 0u; i < kVaryingComponents; ++i)
            color[i] = static_cast<float>(getVaryingValue(location, i));
        return color;
    }
    return tcu::Vec4(static_cast<float>(draw.shadingRate), 1.0f, 0.0f, 1.0f);
}

tcu::TestStatus testFunction(Context &context, ParamsPtr params)
{
    const auto ctx           = context.getContextCommonData();
    const auto &features     = context.getDeviceFeatures();
    const auto &meshFeatures = context.getMeshShaderFeaturesEXT();
    const bool tessFeature   = features.tessellationShader;
    const bool geomFeature   = features.geometryShader;
    const bool vk12Support   = context.contextSupports(ApiVersion(0u, 1u, 2u, 0u));
    const auto deviceExtensions =
        removeUnsupportedShaderObjectExtensions(ctx.vki, ctx.physicalDevice, context.getDeviceExtensions());
    const auto layerCount    = params->getLayerCount();
    const auto viewportCount = params->getViewportCount();
    const auto draws         = getDraws(*params);
    auto &log                = context.getTestContext().getLog();

    // Opaque black, so the attachments are easy to inspect. Covered pixels are told apart by the varying values.
    const tcu::Vec4 clearColor(0.0f, 0.0f, 0.0f, 1.0f);

    // The framebuffer is always wide enough for 3 viewports side by side.
    const tcu::IVec3 fbExtent(static_cast<int>(kViewportSize * kMultiCount), static_cast<int>(kViewportSize), 1);
    const auto vkExtent = makeExtent3D(fbExtent);
    const auto colorUsage =
        static_cast<VkImageUsageFlags>(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    const auto colorSRR = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, layerCount);

    std::vector<std::unique_ptr<ImageWithBuffer>> colorBuffers;
    for (uint32_t i = 0u; i < kColorAttachmentCount; ++i)
        colorBuffers.push_back(std::make_unique<ImageWithBuffer>(ctx.vkd, ctx.device, ctx.allocator, vkExtent,
                                                                 kColorFormat, colorUsage, VK_IMAGE_TYPE_2D, colorSRR,
                                                                 layerCount));

    // Shader objects. All of them use the same push constant range, as required.
    const auto pcStages       = static_cast<VkShaderStageFlags>(VK_SHADER_STAGE_VERTEX_BIT);
    const auto pcSize         = DE_SIZEOF32(PushConstants);
    const auto pcRange        = makePushConstantRange(pcStages, 0u, pcSize);
    const auto pipelineLayout = makePipelineLayout(ctx.vkd, ctx.device, VK_NULL_HANDLE, &pcRange);

    const auto &binaries    = context.getBinaryCollection();
    const auto shaderStages = params->getShaderStages();

    std::vector<VkShaderCreateInfoEXT> createInfos;
    createInfos.reserve(shaderStages.size());

    for (size_t i = 0; i < shaderStages.size(); ++i)
    {
        const auto stage   = shaderStages.at(i);
        const auto &binary = binaries.get(getProgramName(*params, stage, vk12Support));
        const auto linkedNextStage =
            ((i + 1 < shaderStages.size()) ? static_cast<VkShaderStageFlags>(shaderStages.at(i + 1)) : 0u);

        VkShaderCreateInfoEXT createInfo = initVulkanStructure();
        createInfo.flags =
            (params->linked ? static_cast<VkShaderCreateFlagsEXT>(VK_SHADER_CREATE_LINK_STAGE_BIT_EXT) : 0u);
        createInfo.stage = stage;
        createInfo.nextStage =
            (params->linked ? linkedNextStage : getShaderObjectNextStages(stage, tessFeature, geomFeature));
        createInfo.codeType               = VK_SHADER_CODE_TYPE_SPIRV_EXT;
        createInfo.codeSize               = binary.getSize();
        createInfo.pCode                  = binary.getBinary();
        createInfo.pName                  = "main";
        createInfo.pushConstantRangeCount = 1u;
        createInfo.pPushConstantRanges    = &pcRange;

        createInfos.push_back(createInfo);
    }

    // One shader object per element of shaderStages, in the same order (see Params::getStageIndex).
    std::vector<Move<VkShaderEXT>> shaders;
    if (params->linked)
        shaders = createShaders(ctx.vkd, ctx.device, createInfos);
    else
    {
        for (const auto &createInfo : createInfos)
            shaders.push_back(createShader(ctx.vkd, ctx.device, createInfo));
    }

    const auto getShader = [&params, &shaders](VkShaderStageFlagBits stage)
    {
        const auto index = params->getStageIndex(stage);
        return (index ? shaders.at(*index).get() : VK_NULL_HANDLE);
    };

    // Viewports side by side, or a single one covering the whole framebuffer.
    const auto viewportWidth = ((viewportCount > 1u) ? kViewportSize : static_cast<uint32_t>(fbExtent.x()));
    std::vector<VkViewport> viewports;
    std::vector<VkRect2D> scissors;
    for (uint32_t i = 0u; i < viewportCount; ++i)
    {
        const auto offset = static_cast<int32_t>(i * viewportWidth);
        const auto size   = tcu::UVec2(viewportWidth, kViewportSize);
        viewports.push_back(makeViewport(static_cast<float>(offset), 0.0f, static_cast<float>(size.x()),
                                         static_cast<float>(size.y()), 0.0f, 1.0f));
        scissors.push_back(makeRect2D(offset, 0, size.x(), size.y()));
    }

    const CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    beginCommandBuffer(ctx.vkd, cmdBuffer);

    {
        std::vector<VkImageMemoryBarrier> barriers;
        for (const auto &colorBuffer : colorBuffers)
            barriers.push_back(
                makeImageMemoryBarrier(0u, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, colorBuffer->getImage(), colorSRR));
        cmdPipelineImageMemoryBarrier(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, de::dataOrNull(barriers),
                                      barriers.size());
    }

    {
        const auto clearValue = makeClearValueColor(clearColor);

        std::vector<VkRenderingAttachmentInfo> attachmentInfos;
        for (const auto &colorBuffer : colorBuffers)
        {
            VkRenderingAttachmentInfo attachmentInfo = initVulkanStructure();
            attachmentInfo.imageView                 = colorBuffer->getImageView();
            attachmentInfo.imageLayout               = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachmentInfo.loadOp                    = VK_ATTACHMENT_LOAD_OP_CLEAR;
            attachmentInfo.storeOp                   = VK_ATTACHMENT_STORE_OP_STORE;
            attachmentInfo.clearValue                = clearValue;
            attachmentInfos.push_back(attachmentInfo);
        }

        VkRenderingInfo renderingInfo      = initVulkanStructure();
        renderingInfo.renderArea           = makeRect2D(fbExtent);
        renderingInfo.layerCount           = layerCount;
        renderingInfo.colorAttachmentCount = de::sizeU32(attachmentInfos);
        renderingInfo.pColorAttachments    = de::dataOrNull(attachmentInfos);

        ctx.vkd.cmdBeginRendering(cmdBuffer, &renderingInfo);
    }

    setDefaultShaderObjectDynamicStates(ctx.vkd, cmdBuffer, deviceExtensions, params->getTopology());

    // Override the default states that depend on the number of viewports and color attachments.
    ctx.vkd.cmdSetViewportWithCount(cmdBuffer, de::sizeU32(viewports), de::dataOrNull(viewports));
    ctx.vkd.cmdSetScissorWithCount(cmdBuffer, de::sizeU32(scissors), de::dataOrNull(scissors));
    if (de::contains(deviceExtensions.begin(), deviceExtensions.end(), std::string("VK_NV_viewport_swizzle")))
    {
        // The swizzle count must not be lower than the viewport count.
        const VkViewportSwizzleNV identitySwizzle = {
            VK_VIEWPORT_COORDINATE_SWIZZLE_POSITIVE_X_NV, // VkViewportCoordinateSwizzleNV x;
            VK_VIEWPORT_COORDINATE_SWIZZLE_POSITIVE_Y_NV, // VkViewportCoordinateSwizzleNV y;
            VK_VIEWPORT_COORDINATE_SWIZZLE_POSITIVE_Z_NV, // VkViewportCoordinateSwizzleNV z;
            VK_VIEWPORT_COORDINATE_SWIZZLE_POSITIVE_W_NV, // VkViewportCoordinateSwizzleNV w;
        };
        const std::vector<VkViewportSwizzleNV> swizzles(viewports.size(), identitySwizzle);
        ctx.vkd.cmdSetViewportSwizzleNV(cmdBuffer, 0u, de::sizeU32(swizzles), de::dataOrNull(swizzles));
    }
    {
        const std::vector<VkBool32> blendEnables(kColorAttachmentCount, VK_FALSE);
        const VkColorBlendEquationEXT blendEquation = {
            VK_BLEND_FACTOR_ONE,  // VkBlendFactor srcColorBlendFactor;
            VK_BLEND_FACTOR_ZERO, // VkBlendFactor dstColorBlendFactor;
            VK_BLEND_OP_ADD,      // VkBlendOp colorBlendOp;
            VK_BLEND_FACTOR_ONE,  // VkBlendFactor srcAlphaBlendFactor;
            VK_BLEND_FACTOR_ZERO, // VkBlendFactor dstAlphaBlendFactor;
            VK_BLEND_OP_ADD,      // VkBlendOp alphaBlendOp;
        };
        const std::vector<VkColorBlendEquationEXT> blendEquations(kColorAttachmentCount, blendEquation);
        const std::vector<VkColorComponentFlags> writeMasks(kColorAttachmentCount,
                                                            (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                                             VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT));

        ctx.vkd.cmdSetColorBlendEnableEXT(cmdBuffer, 0u, de::sizeU32(blendEnables), de::dataOrNull(blendEnables));
        ctx.vkd.cmdSetColorBlendEquationEXT(cmdBuffer, 0u, de::sizeU32(blendEquations), de::dataOrNull(blendEquations));
        ctx.vkd.cmdSetColorWriteMaskEXT(cmdBuffer, 0u, de::sizeU32(writeMasks), de::dataOrNull(writeMasks));

        if (de::contains(deviceExtensions.begin(), deviceExtensions.end(), std::string("VK_EXT_color_write_enable")))
        {
            const std::vector<VkBool32> writeEnables(kColorAttachmentCount, VK_TRUE);
            ctx.vkd.cmdSetColorWriteEnableEXT(cmdBuffer, de::sizeU32(writeEnables), de::dataOrNull(writeEnables));
        }
    }
    if (params->usesShadingRate())
    {
        // Use the primitive shading rate as is.
        const VkExtent2D fragmentSize                          = makeExtent2D(1u, 1u);
        const VkFragmentShadingRateCombinerOpKHR combinerOps[] = {
            VK_FRAGMENT_SHADING_RATE_COMBINER_OP_REPLACE_KHR,
            VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR,
        };
        ctx.vkd.cmdSetFragmentShadingRateKHR(cmdBuffer, &fragmentSize, combinerOps);
    }

    for (const auto &draw : draws)
    {
        // Bind the shaders for every stage enabled in the device, using VK_NULL_HANDLE for unused ones.
        std::vector<VkShaderStageFlagBits> bindStages{VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT};
        if (tessFeature)
        {
            bindStages.push_back(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT);
            bindStages.push_back(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT);
        }
        if (geomFeature)
            bindStages.push_back(VK_SHADER_STAGE_GEOMETRY_BIT);
        if (meshFeatures.taskShader)
            bindStages.push_back(VK_SHADER_STAGE_TASK_BIT_EXT);
        if (meshFeatures.meshShader)
            bindStages.push_back(VK_SHADER_STAGE_MESH_BIT_EXT);

        std::vector<VkShaderEXT> bindShaders;
        for (const auto stage : bindStages)
        {
            const bool skipStage = (!draw.allStages && stage == VK_SHADER_STAGE_GEOMETRY_BIT);
            bindShaders.push_back(skipStage ? VK_NULL_HANDLE : getShader(stage));
        }

        ctx.vkd.cmdBindShadersEXT(cmdBuffer, de::sizeU32(bindStages), de::dataOrNull(bindStages),
                                  de::dataOrNull(bindShaders));
        ctx.vkd.cmdPushConstants(cmdBuffer, *pipelineLayout, pcStages, 0u, pcSize, &draw.quad);
        ctx.vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
    }

    ctx.vkd.cmdEndRendering(cmdBuffer);

    for (const auto &colorBuffer : colorBuffers)
        copyImageToBuffer(ctx.vkd, cmdBuffer, colorBuffer->getImage(), colorBuffer->getBuffer(), fbExtent.swizzle(0, 1),
                          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, layerCount,
                          VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    // Returns the draw covering the given pixel, if any.
    const auto findDraw = [&](int x, int y, int layer) -> const DrawInfo *
    {
        for (const auto &draw : draws)
        {
            if (draw.layer != layer)
                continue;

            const int vpOffset = draw.viewportIndex * static_cast<int>(viewportWidth);
            const int vpWidth  = static_cast<int>(viewportWidth);
            const int vpHeight = static_cast<int>(kViewportSize);

            // Quad edges in normalized device coordinates, converted to pixels in the viewport. The edges fall on pixel
            // boundaries, so there is no ambiguity in pixel coverage.
            const auto toPixels = [](float ndc, int size)
            { return static_cast<int>((ndc + 1.0f) * 0.5f * static_cast<float>(size)); };
            const auto &quad = draw.quad;

            const int x0 = vpOffset + toPixels(quad.offset.x(), vpWidth);
            const int x1 = vpOffset + toPixels(quad.offset.x() + quad.scale.x(), vpWidth);
            const int y0 = toPixels(quad.offset.y(), vpHeight);
            const int y1 = toPixels(quad.offset.y() + quad.scale.y(), vpHeight);

            if (x >= x0 && x < x1 && y >= y0 && y < y1)
                return &draw;
        }
        return nullptr;
    };

    const auto tcuFormat                  = mapVkFormat(kColorFormat);
    const uint32_t maxErrorsPerAttachment = 10u;
    const tcu::Vec4 threshold(0.0f); // Exact comparison.
    bool fail = false;

    for (uint32_t attIdx = 0u; attIdx < kColorAttachmentCount; ++attIdx)
    {
        auto &bufferAlloc = colorBuffers.at(attIdx)->getBufferAllocation();
        invalidateAlloc(ctx.vkd, ctx.device, bufferAlloc);

        const tcu::ConstPixelBufferAccess result(tcuFormat, fbExtent.x(), fbExtent.y(), static_cast<int>(layerCount),
                                                 bufferAlloc.getHostPtr());
        tcu::TextureLevel referenceLevel(tcuFormat, result.getWidth(), result.getHeight(), result.getDepth());
        const auto reference = referenceLevel.getAccess();
        uint32_t errorCount  = 0u;
        std::vector<bool> layerFailed(static_cast<size_t>(result.getDepth()), false);

        // Build the reference and log the first unexpected values as text.
        for (int z = 0; z < result.getDepth(); ++z)
            for (int y = 0; y < result.getHeight(); ++y)
                for (int x = 0; x < result.getWidth(); ++x)
                {
                    const auto draw     = findDraw(x, y, z);
                    const auto expected = ((draw != nullptr) ? getCoveredColor(attIdx, *draw) : clearColor);
                    const auto resColor = result.getPixel(x, y, z);

                    reference.setPixel(expected, x, y, z);

                    if (resColor != expected)
                    {
                        fail              = true;
                        layerFailed.at(z) = true;
                        if (errorCount < maxErrorsPerAttachment)
                            log << tcu::TestLog::Message << "Unexpected value in color attachment " << attIdx
                                << " at layer " << z << ", pixel (" << x << ", " << y << "): expected " << expected
                                << " but found " << resColor << tcu::TestLog::EndMessage;
                        ++errorCount;
                    }
                }

        if (errorCount > maxErrorsPerAttachment)
            log << tcu::TestLog::Message << "Color attachment " << attIdx << ": " << errorCount
                << " unexpected values in total" << tcu::TestLog::EndMessage;

        // Log the result, reference and error mask of each failed layer (or every layer, if requested) through the
        // standard comparison, which needs to be called separately for each layer.
        for (int z = 0; z < result.getDepth(); ++z)
        {
            if (layerFailed.at(z) || log.logAllImages())
            {
                const auto width    = result.getWidth();
                const auto height   = result.getHeight();
                const auto setName  = "ColorAttachment" + std::to_string(attIdx) + "Layer" + std::to_string(z);
                const auto setDesc  = "Color attachment " + std::to_string(attIdx) + ", layer " + std::to_string(z);
                const auto resLayer = tcu::getSubregion(result, 0, 0, z, width, height, 1);
                const auto refLayer = tcu::getSubregion(reference, 0, 0, z, width, height, 1);

                tcu::floatThresholdCompare(log, setName.c_str(), setDesc.c_str(), refLayer, resLayer, threshold,
                                           tcu::COMPARE_LOG_ON_ERROR);
            }
        }
    }

    if (fail)
        TCU_FAIL("Unexpected values in color attachments; check log for details --");

    return tcu::TestStatus::pass("Pass");
}

void addLinkCases(tcu::TestCaseGroup *group, Builtins builtins, Stages stages, bool lastWrites)
{
    for (const bool linked : {false, true})
    {
        const Params params{builtins, stages, lastWrites, linked};

        // Linked shaders must be bound together, so the same vertex shader cannot be used without the geometry one.
        if (linked && params.twoRoles())
            continue;

        addFunctionCaseWithPrograms(group, (linked ? "linked" : "unlinked"), checkSupport, initPrograms, testFunction,
                                    std::make_shared<const Params>(params));
    }
}

void addStageGroups(tcu::TestCaseGroup *group, Builtins builtins)
{
    const struct
    {
        Stages stages;
        const char *name;
    } stageCases[] = {
        {Stages::VERT_TESC, "vert_tesc"},
        {Stages::VERT_GEOM, "vert_geom"},
        {Stages::TESE_GEOM, "tese_geom"},
        {Stages::VERT_GEOM_THEN_VERT, "vert_geom_then_vert"},
    };

    for (const auto &stageCase : stageCases)
    {
        const auto stages = stageCase.stages;

        // The tessellation evaluation shader cannot write PrimitiveShadingRateKHR.
        if (builtins == Builtins::PRIMITIVE_SHADING_RATE && stages == Stages::TESE_GEOM)
            continue;

        // Clip and cull distances from the vertex shader would remove the second draw.
        if ((builtins == Builtins::CLIP_CULL_POINT_SIZE || builtins == Builtins::ALL) &&
            stages == Stages::VERT_GEOM_THEN_VERT)
            continue;

        addTestGroup2(group, stageCase.name,
                      [builtins, stages](tcu::TestCaseGroup *stageGroup)
                      {
                          for (const bool lastWrites : {true, false})
                          {
                              // The last stage is the tessellation evaluation shader, which cannot write the rate.
                              if (lastWrites && builtins == Builtins::PRIMITIVE_SHADING_RATE &&
                                  stages == Stages::VERT_TESC)
                                  continue;

                              addTestGroup2(stageGroup, (lastWrites ? "last_writes" : "last_omits"),
                                            [builtins, stages, lastWrites](tcu::TestCaseGroup *writesGroup)
                                            { addLinkCases(writesGroup, builtins, stages, lastWrites); });
                          }
                      });
    }
}

} // namespace

tcu::TestCaseGroup *createShaderObjectNonLastStageBuiltinTests(tcu::TestContext &testCtx)
{
    return createTestGroup2(testCtx, "non_last_stage_builtins",
                            [](tcu::TestCaseGroup *group)
                            {
                                const struct
                                {
                                    Builtins builtins;
                                    const char *name;
                                } builtinCases[] = {
                                    {Builtins::LAYER, "layer"},
                                    {Builtins::VIEWPORT_INDEX, "viewport_index"},
                                    {Builtins::PRIMITIVE_SHADING_RATE, "primitive_shading_rate"},
                                    {Builtins::CLIP_CULL_POINT_SIZE, "clip_cull_point_size"},
                                    {Builtins::ALL, "all"},
                                };

                                for (const auto &builtinCase : builtinCases)
                                {
                                    const auto builtins = builtinCase.builtins;
                                    addTestGroup2(group, builtinCase.name,
                                                  [builtins](tcu::TestCaseGroup *builtinGroup)
                                                  { addStageGroups(builtinGroup, builtins); });
                                }
                            });
}

} // namespace ShaderObject
} // namespace vkt
