/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2016-2024 The Khronos Group Inc.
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
 * \file  vktImageAtomicOperationTests.cpp
 * \brief Image atomic operation tests
 *//*--------------------------------------------------------------------*/

#include "vktImageAtomicOperationTests.hpp"
#include "vktImageAtomicSpirvShaders.hpp"

#include "deFloat16.h"
#include "deUniquePtr.hpp"
#include "deStringUtil.hpp"
#include "deSTLUtil.hpp"

#include "vktTestCaseUtil.hpp"
#include "vkPrograms.hpp"
#include "vkImageUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkBarrierUtil.hpp"
#include "vktImageTestsUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkRef.hpp"
#include "vkRefUtil.hpp"
#include "vkTypeUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkBufferWithMemory.hpp"

#include "tcuTextureUtil.hpp"
#include "tcuTexture.hpp"
#include "tcuVectorType.hpp"
#include "tcuStringTemplate.hpp"
#include <cstring>

class Half
{
public:
    static Half create(float value)
    {
        Half h;
        h.m_value = floatToHalf(value);
        return h;
    }
    inline deFloat16 getValue(void) const
    {
        return m_value;
    }

    inline Half operator+(const Half &other) const
    {
        return create(halfToFloat(m_value) + halfToFloat(other.getValue()));
    }
    inline Half operator*(const Half &other) const
    {
        return create(halfToFloat(m_value) * halfToFloat(other.getValue()));
    }
    inline Half operator/(const Half &other) const
    {
        return create(halfToFloat(m_value) / halfToFloat(other.getValue()));
    }
    inline Half operator-(const Half &other) const
    {
        return create(halfToFloat(m_value) - halfToFloat(other.getValue()));
    }

    inline Half &operator+=(const Half &other)
    {
        m_value = floatToHalf(halfToFloat(other.getValue()) + halfToFloat(m_value));
        return *this;
    }
    inline Half &operator*=(const Half &other)
    {
        m_value = floatToHalf(halfToFloat(other.getValue()) * halfToFloat(m_value));
        return *this;
    }
    inline Half &operator/=(const Half &other)
    {
        m_value = floatToHalf(halfToFloat(other.getValue()) / halfToFloat(m_value));
        return *this;
    }
    inline Half &operator-=(const Half &other)
    {
        m_value = floatToHalf(halfToFloat(other.getValue()) - halfToFloat(m_value));
        return *this;
    }

    inline bool operator==(const Half &other) const
    {
        return m_value == other.m_value;
    }
    inline bool operator!=(const Half &other) const
    {
        return m_value != other.m_value;
    }
    inline bool operator<(const Half &other) const
    {
        return halfToFloat(m_value) < halfToFloat(other.m_value);
    }
    inline bool operator>(const Half &other) const
    {
        return halfToFloat(m_value) > halfToFloat(other.m_value);
    }
    inline bool operator<=(const Half &other) const
    {
        return halfToFloat(m_value) <= halfToFloat(other.m_value);
    }
    inline bool operator>=(const Half &other) const
    {
        return halfToFloat(m_value) >= halfToFloat(other.m_value);
    }

    inline Half &operator=(const float f)
    {
        m_value = floatToHalf(f);
        return *this;
    }
    Half(float value)
    {
        m_value = floatToHalf(value);
    }
    Half(int value) : Half((float)value)
    {
    }
    Half(uint32_t value) : Half((float)value)
    {
    }
    Half(uint64_t value) : Half((float)value)
    {
    }
    Half() : Half(0)
    {
    }

    template <class T>
    inline T to(void) const
    {
        return (T)halfToFloat(m_value);
    }

    inline static deFloat16 floatToHalf(float f);
    inline static float halfToFloat(deFloat16 h);

private:
    deFloat16 m_value;
};

inline deFloat16 Half::floatToHalf(float f)
{
    tcu::Float<uint16_t, 5, 10, 15, tcu::FLOAT_HAS_SIGN> v(f);
    return v.bits();
}

inline float Half::halfToFloat(deFloat16 h)
{
    return tcu::Float16((uint16_t)h).asFloat();
}

class F16Vec2 : public tcu::Vector<Half, 2>
{
    using BaseT = tcu::Vector<Half, 2>;

public:
    F16Vec2(const BaseT &v) : BaseT(v)
    {
    }
    F16Vec2(int i) : F16Vec2((float)i)
    {
    }
    F16Vec2(uint32_t i) : F16Vec2((float)i)
    {
    }
    F16Vec2(uint64_t i) : F16Vec2((float)i)
    {
    }
    F16Vec2(float f) : F16Vec2(f, f)
    {
    }
    F16Vec2(float f0, float f1)
    {
        m_data[0] = f0;
        m_data[1] = f1;
    }
    F16Vec2(Half h0, Half h1)
    {
        m_data[0] = h0;
        m_data[1] = h1;
    }
    F16Vec2() : F16Vec2(0)
    {
    }
};

class F16Vec4 : public tcu::Vector<Half, 4>
{
    using BaseT = tcu::Vector<Half, 4>;

public:
    F16Vec4(const BaseT &v) : BaseT(v)
    {
    }
    F16Vec4(int i) : F16Vec4((float)i)
    {
    }
    F16Vec4(uint32_t i) : F16Vec4((float)i)
    {
    }
    F16Vec4(uint64_t i) : F16Vec4((float)i)
    {
    }
    F16Vec4(float f) : F16Vec4(f, f, f, f)
    {
    }
    F16Vec4(float f0, float f1, float f2, float f3)
    {
        m_data[0] = f0;
        m_data[1] = f1;
        m_data[2] = f2;
        m_data[3] = f3;
    }
    F16Vec4(Half h0, Half h1, Half h2, Half h3)
    {
        m_data[0] = h0;
        m_data[1] = h1;
        m_data[2] = h2;
        m_data[3] = h3;
    }
    F16Vec4() : F16Vec4(0)
    {
    }
};

namespace de
{
template <>
inline F16Vec2 min<F16Vec2>(F16Vec2 a, F16Vec2 b)
{
    return F16Vec2(de::min(a[0], b[0]), de::min(a[1], b[1]));
}
template <>
inline F16Vec2 max<F16Vec2>(F16Vec2 a, F16Vec2 b)
{
    return F16Vec2(de::max(a[0], b[0]), de::max(a[1], b[1]));
}
template <>
inline F16Vec4 min<F16Vec4>(F16Vec4 a, F16Vec4 b)
{
    return F16Vec4(de::min(a[0], b[0]), de::min(a[1], b[1]), de::min(a[2], b[2]), de::min(a[3], b[3]));
}
template <>
inline F16Vec4 max<F16Vec4>(F16Vec4 a, F16Vec4 b)
{
    return F16Vec4(de::max(a[0], b[0]), de::max(a[1], b[1]), de::max(a[2], b[2]), de::max(a[3], b[3]));
}
} // namespace de

namespace vkt
{
namespace image
{
namespace
{

using namespace vk;
using namespace std;
using de::toString;

using tcu::ConstPixelBufferAccess;
using tcu::CubeFace;
using tcu::IVec2;
using tcu::IVec3;
using tcu::IVec4;
using tcu::PixelBufferAccess;
using tcu::TestContext;
using tcu::Texture1D;
using tcu::Texture2D;
using tcu::Texture2DArray;
using tcu::Texture3D;
using tcu::TextureCube;
using tcu::TextureFormat;
using tcu::UVec3;
using tcu::UVec4;
using tcu::Vec4;
using tcu::Vector;

enum
{
    NUM_INVOCATIONS_PER_PIXEL = 5u
};

enum AtomicOperation
{
    ATOMIC_OPERATION_ADD = 0,
    ATOMIC_OPERATION_SUB,
    ATOMIC_OPERATION_INC,
    ATOMIC_OPERATION_DEC,
    ATOMIC_OPERATION_MIN,
    ATOMIC_OPERATION_MAX,
    ATOMIC_OPERATION_AND,
    ATOMIC_OPERATION_OR,
    ATOMIC_OPERATION_XOR,
    ATOMIC_OPERATION_EXCHANGE,
    ATOMIC_OPERATION_COMPARE_EXCHANGE,

    ATOMIC_OPERATION_LAST
};

enum class ShaderReadType
{
    NORMAL = 0,
    SPARSE,
};

enum class ImageBackingType
{
    NORMAL = 0,
    SPARSE,
};

static string getCoordStr(const ImageType imageType, const std::string &x, const std::string &y, const std::string &z)
{
    switch (imageType)
    {
    case IMAGE_TYPE_1D:
    case IMAGE_TYPE_BUFFER:
        return x;
    case IMAGE_TYPE_1D_ARRAY:
    case IMAGE_TYPE_2D:
        return string("ivec2(" + x + "," + y + ")");
    case IMAGE_TYPE_2D_ARRAY:
    case IMAGE_TYPE_3D:
    case IMAGE_TYPE_CUBE:
    case IMAGE_TYPE_CUBE_ARRAY:
        return string("ivec3(" + x + "," + y + "," + z + ")");
    default:
        DE_ASSERT(false);
        return "";
    }
}

static string getComponentTypeStr(tcu::TextureFormat format, uint32_t componentWidth, bool intFormat, bool uintFormat,
                                  bool floatFormat)
{
    DE_ASSERT(intFormat || uintFormat || floatFormat);

    const bool is64 = (componentWidth == 64);
    if (format.type == tcu::TextureFormat::HALF_FLOAT)
    {
        DE_ASSERT(floatFormat);
        return string("f16vec") + to_string(tcu::getNumUsedChannels(format.order));
    }

    if (intFormat)
        return (is64 ? "int64_t" : "int");
    if (uintFormat)
        return (is64 ? "uint64_t" : "uint");
    if (floatFormat)
        return (is64 ? "double" : "float");

    return "";
}

static string getVec4TypeStr(uint32_t componentWidth, bool intFormat, bool uintFormat, bool floatFormat)
{
    DE_ASSERT(intFormat || uintFormat || floatFormat);

    const bool is64 = (componentWidth == 64);

    if (intFormat)
        return (is64 ? "i64vec4" : "ivec4");
    if (uintFormat)
        return (is64 ? "u64vec4" : "uvec4");
    if (floatFormat)
        return (is64 ? "f64vec4" : "vec4");

    return "";
}

static string getAtomicFuncArgumentShaderStr(const tcu::TextureFormat format, const AtomicOperation op, const string &x,
                                             const string &y, const string &z, const IVec3 &gridSize)
{
    switch (op)
    {
    case ATOMIC_OPERATION_ADD:
    case ATOMIC_OPERATION_AND:
    case ATOMIC_OPERATION_OR:
    case ATOMIC_OPERATION_XOR:
        if (format.type == tcu::TextureFormat::HALF_FLOAT)
        {
            return string("(" + x + " + 2*" + y + " + 3*" + z + ")");
        }
        else
        {
            return string("(" + x + "*" + x + " + " + y + "*" + y + " + " + z + "*" + z + ")");
        }
    case ATOMIC_OPERATION_MIN:
    case ATOMIC_OPERATION_MAX:
        // multiply by (1-2*(value % 2) to make half of the data negative
        // this will result in generating large numbers for uint formats
        if (format.type == tcu::TextureFormat::HALF_FLOAT)
        {
            return string("((1 - 2*(" + x + " % 2)) * (" + x + " + 2*" + y + " + 3*" + z + "))");
        }
        else
        {
            return string("((1 - 2*(" + x + " % 2)) * (" + x + "*" + x + " + " + y + "*" + y + " + " + z + "*" + z +
                          "))");
        }
    case ATOMIC_OPERATION_EXCHANGE:
    case ATOMIC_OPERATION_COMPARE_EXCHANGE:
        if (format.type == tcu::TextureFormat::HALF_FLOAT)
        {
            // Only use values exactly representable with 10-bit mantissa.
            return string("(((" + z + "*" + toString(gridSize.x()) + " + " + x + ")*" + toString(gridSize.y()) + " + " +
                          y + ") % 1024)");
        }
        else
        {
            return string("((" + z + "*" + toString(gridSize.x()) + " + " + x + ")*" + toString(gridSize.y()) + " + " +
                          y + ")");
        }
    default:
        DE_ASSERT(false);
        return "";
    }
}

static string getAtomicOperationCaseName(const AtomicOperation op)
{
    switch (op)
    {
    case ATOMIC_OPERATION_ADD:
        return string("add");
    case ATOMIC_OPERATION_SUB:
        return string("sub");
    case ATOMIC_OPERATION_INC:
        return string("inc");
    case ATOMIC_OPERATION_DEC:
        return string("dec");
    case ATOMIC_OPERATION_MIN:
        return string("min");
    case ATOMIC_OPERATION_MAX:
        return string("max");
    case ATOMIC_OPERATION_AND:
        return string("and");
    case ATOMIC_OPERATION_OR:
        return string("or");
    case ATOMIC_OPERATION_XOR:
        return string("xor");
    case ATOMIC_OPERATION_EXCHANGE:
        return string("exchange");
    case ATOMIC_OPERATION_COMPARE_EXCHANGE:
        return string("compare_exchange");
    default:
        DE_ASSERT(false);
        return "";
    }
}

static string getAtomicOperationShaderFuncName(const AtomicOperation op)
{
    switch (op)
    {
    case ATOMIC_OPERATION_ADD:
        return string("imageAtomicAdd");
    case ATOMIC_OPERATION_MIN:
        return string("imageAtomicMin");
    case ATOMIC_OPERATION_MAX:
        return string("imageAtomicMax");
    case ATOMIC_OPERATION_AND:
        return string("imageAtomicAnd");
    case ATOMIC_OPERATION_OR:
        return string("imageAtomicOr");
    case ATOMIC_OPERATION_XOR:
        return string("imageAtomicXor");
    case ATOMIC_OPERATION_EXCHANGE:
        return string("imageAtomicExchange");
    case ATOMIC_OPERATION_COMPARE_EXCHANGE:
        return string("imageAtomicCompSwap");
    default:
        DE_ASSERT(false);
        return "";
    }
}

template <typename T>
T getOperationInitialValue(const AtomicOperation op)
{
    int ret = 0;
    switch (op)
    {
    // \note 18 is just an arbitrary small nonzero value.
    case ATOMIC_OPERATION_ADD:
        ret = 18;
        break;
    case ATOMIC_OPERATION_INC:
        ret = 18;
        break;
    case ATOMIC_OPERATION_SUB:
        ret = (1 << 24) - 1;
        break;
    case ATOMIC_OPERATION_DEC:
        ret = (1 << 24) - 1;
        break;
    case ATOMIC_OPERATION_MIN:
        ret = (1 << 15) - 1;
        break;
    case ATOMIC_OPERATION_MAX:
        ret = 18;
        break;
    case ATOMIC_OPERATION_AND:
        ret = (1 << 15) - 1;
        break;
    case ATOMIC_OPERATION_OR:
        ret = 18;
        break;
    case ATOMIC_OPERATION_XOR:
        ret = 18;
        break;
    case ATOMIC_OPERATION_EXCHANGE:
        ret = 18;
        break;
    case ATOMIC_OPERATION_COMPARE_EXCHANGE:
        ret = 18;
        break;
    default:
        DE_ASSERT(false);
        ret = 0xFFFFFFFF;
        break;
    }
    return T(ret);
}

template <>
int64_t getOperationInitialValue<int64_t>(const AtomicOperation op)
{
    switch (op)
    {
    // \note 0x000000BEFFFFFF18 is just an arbitrary nonzero value.
    case ATOMIC_OPERATION_ADD:
        return 0x000000BEFFFFFF18;
    case ATOMIC_OPERATION_INC:
        return 0x000000BEFFFFFF18;
    case ATOMIC_OPERATION_SUB:
        return (1ull << 56) - 1;
    case ATOMIC_OPERATION_DEC:
        return (1ull << 56) - 1;
    case ATOMIC_OPERATION_MIN:
        return (1ull << 47) - 1;
    case ATOMIC_OPERATION_MAX:
        return 0x000000BEFFFFFF18;
    case ATOMIC_OPERATION_AND:
        return (1ull << 47) - 1;
    case ATOMIC_OPERATION_OR:
        return 0x000000BEFFFFFF18;
    case ATOMIC_OPERATION_XOR:
        return 0x000000BEFFFFFF18;
    case ATOMIC_OPERATION_EXCHANGE:
        return 0x000000BEFFFFFF18;
    case ATOMIC_OPERATION_COMPARE_EXCHANGE:
        return 0x000000BEFFFFFF18;
    default:
        DE_ASSERT(false);
        return 0xFFFFFFFFFFFFFFFF;
    }
}

template <>
uint64_t getOperationInitialValue<uint64_t>(const AtomicOperation op)
{
    return (uint64_t)getOperationInitialValue<int64_t>(op);
}

template <typename T>
static T getAtomicFuncArgument(const tcu::TextureFormat format, const AtomicOperation op, const IVec3 &invocationID,
                               const IVec3 &gridSize)
{
    const int x = static_cast<int>(invocationID.x());
    const int y = static_cast<int>(invocationID.y());
    const int z = static_cast<int>(invocationID.z());

    int ret = 0;

    switch (op)
    {
    // \note Fall-throughs.
    case ATOMIC_OPERATION_ADD:
    case ATOMIC_OPERATION_SUB:
    case ATOMIC_OPERATION_AND:
    case ATOMIC_OPERATION_OR:
    case ATOMIC_OPERATION_XOR:
        if (format.type == tcu::TextureFormat::HALF_FLOAT)
        {
            ret = x + 2 * y + 3 * z;
        }
        else
        {
            ret = x * x + y * y + z * z;
        }
        break;
    case ATOMIC_OPERATION_INC:
    case ATOMIC_OPERATION_DEC:
        ret = 1;
        break;
    case ATOMIC_OPERATION_MIN:
    case ATOMIC_OPERATION_MAX:
        // multiply half of the data by -1
        if (format.type == tcu::TextureFormat::HALF_FLOAT)
        {
            ret = (1 - 2 * (x % 2)) * (x + 2 * y + 3 * z);
        }
        else
        {
            ret = (1 - 2 * (x % 2)) * (x * x + y * y + z * z);
        }
        break;
    case ATOMIC_OPERATION_EXCHANGE:
    case ATOMIC_OPERATION_COMPARE_EXCHANGE:
        if (format.type == tcu::TextureFormat::HALF_FLOAT)
        {
            // Only use values exactly representable with 10-bit mantissa.
            ret = ((z * gridSize.x() + x) * gridSize.y() + y) % 1024;
        }
        else
        {
            ret = (z * gridSize.x() + x) * gridSize.y() + y;
        }
        break;
    default:
        DE_ASSERT(false);
        ret = -1;
        break;
    }
    return T(ret);
}

//! An order-independent operation is one for which the end result doesn't depend on the order in which the operations are carried (i.e. is both commutative and associative).
static bool isOrderIndependentAtomicOperation(const AtomicOperation op)
{
    return op == ATOMIC_OPERATION_ADD || op == ATOMIC_OPERATION_SUB || op == ATOMIC_OPERATION_INC ||
           op == ATOMIC_OPERATION_DEC || op == ATOMIC_OPERATION_MIN || op == ATOMIC_OPERATION_MAX ||
           op == ATOMIC_OPERATION_AND || op == ATOMIC_OPERATION_OR || op == ATOMIC_OPERATION_XOR;
}

//! Checks if the operation needs an SPIR-V shader.
static bool isSpirvAtomicOperation(const AtomicOperation op)
{
    return op == ATOMIC_OPERATION_SUB || op == ATOMIC_OPERATION_INC || op == ATOMIC_OPERATION_DEC;
}

//! Returns the SPIR-V assembler name of the given operation.
static std::string getSpirvAtomicOpName(const AtomicOperation op)
{
    switch (op)
    {
    case ATOMIC_OPERATION_SUB:
        return "OpAtomicISub";
    case ATOMIC_OPERATION_INC:
        return "OpAtomicIIncrement";
    case ATOMIC_OPERATION_DEC:
        return "OpAtomicIDecrement";
    default:
        break;
    }

    DE_ASSERT(false);
    return "";
}

//! Returns true if the given SPIR-V operation does not need the last argument, compared to OpAtomicIAdd.
static bool isSpirvAtomicNoLastArgOp(const AtomicOperation op)
{
    switch (op)
    {
    case ATOMIC_OPERATION_SUB:
        return false;
    case ATOMIC_OPERATION_INC: // fallthrough
    case ATOMIC_OPERATION_DEC:
        return true;
    default:
        break;
    }

    DE_ASSERT(false);
    return false;
}

Half operator&(const Half &a, const Half &b)
{
    DE_UNREF(a);
    DE_UNREF(b);
    DE_ASSERT(0);
    return Half(0);
}

Half operator|(const Half &a, const Half &b)
{
    DE_UNREF(a);
    DE_UNREF(b);
    DE_ASSERT(0);
    return Half(0);
}

Half operator^(const Half &a, const Half &b)
{
    DE_UNREF(a);
    DE_UNREF(b);
    DE_ASSERT(0);
    return Half(0);
}

F16Vec2 operator&(const F16Vec2 &a, const F16Vec2 &b)
{
    DE_UNREF(a);
    DE_UNREF(b);
    DE_ASSERT(0);
    return F16Vec2(0);
}

F16Vec2 operator|(const F16Vec2 &a, const F16Vec2 &b)
{
    DE_UNREF(a);
    DE_UNREF(b);
    DE_ASSERT(0);
    return F16Vec2(0);
}

F16Vec2 operator^(const F16Vec2 &a, const F16Vec2 &b)
{
    DE_UNREF(a);
    DE_UNREF(b);
    DE_ASSERT(0);
    return F16Vec2(0);
}

F16Vec4 operator&(const F16Vec4 &a, const F16Vec4 &b)
{
    DE_UNREF(a);
    DE_UNREF(b);
    DE_ASSERT(0);
    return F16Vec4(0);
}

F16Vec4 operator|(const F16Vec4 &a, const F16Vec4 &b)
{
    DE_UNREF(a);
    DE_UNREF(b);
    DE_ASSERT(0);
    return F16Vec4(0);
}

F16Vec4 operator^(const F16Vec4 &a, const F16Vec4 &b)
{
    DE_UNREF(a);
    DE_UNREF(b);
    DE_ASSERT(0);
    return F16Vec4(0);
}

//! Computes the result of an atomic operation where "a" is the data operated on and "b" is the parameter to the atomic function.
template <typename T>
static T computeBinaryAtomicOperationResult(const AtomicOperation op, const T a, const T b)
{
    switch (op)
    {
    case ATOMIC_OPERATION_INC: // fallthrough.
    case ATOMIC_OPERATION_ADD:
        return a + b;
    case ATOMIC_OPERATION_DEC: // fallthrough.
    case ATOMIC_OPERATION_SUB:
        return a - b;
    case ATOMIC_OPERATION_MIN:
        return de::min(a, b);
    case ATOMIC_OPERATION_MAX:
        return de::max(a, b);
    case ATOMIC_OPERATION_AND:
        return a & b;
    case ATOMIC_OPERATION_OR:
        return a | b;
    case ATOMIC_OPERATION_XOR:
        return a ^ b;
    case ATOMIC_OPERATION_EXCHANGE:
        return b;
    case ATOMIC_OPERATION_COMPARE_EXCHANGE:
    {
        constexpr uint64_t val = (uint64_t)(sizeof(T) == 8 ? 0xBEFFFFFF18 : 18);
        return (a == T(val)) ? b : a;
    }
    default:
        DE_ASSERT(false);
        return T(-1);
    }
}

VkImageUsageFlags getUsageFlags(bool useTransfer)
{
    VkImageUsageFlags usageFlags = VK_IMAGE_USAGE_STORAGE_BIT;

    if (useTransfer)
        usageFlags |= (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);

    return usageFlags;
}

void AddFillReadShader(SourceCollections &sourceCollections, const ImageType &imageType,
                       const tcu::TextureFormat &format, const string &componentType, const string &vec4Type)
{
    const string imageInCoord         = getCoordStr(imageType, "gx", "gy", "gz");
    const string shaderImageFormatStr = getShaderImageFormatQualifier(format);
    const string shaderImageTypeStr   = getShaderImageType(format, imageType);
    const auto componentWidth         = getFormatComponentWidth(mapTextureFormat(format), 0u);
    const string extensions =
        ((componentWidth == 64u) ? "#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require\n"
                                   "#extension GL_EXT_shader_image_int64 : require\n" :
                                   "#extension GL_EXT_shader_explicit_arithmetic_types_float16 : enable\n");

    const string constructVec4 =
        (format.type == tcu::TextureFormat::HALF_FLOAT && tcu::getNumUsedChannels(format.order) == 2) ?
            "#define TOVEC4(x) " + vec4Type + "(x, 0, 0)\n" :
            "#define TOVEC4(x) " + vec4Type + "(x)\n";

    const string fillShader =
        "#version 450\n" + extensions + "precision highp " + shaderImageTypeStr +
        ";\n"
        "\n"
        "layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;\n"
        "layout (" +
        shaderImageFormatStr + ", binding=0) coherent uniform " + shaderImageTypeStr +
        " u_resultImage;\n"
        "\n"
        "layout(std430, binding = 1) buffer inputBuffer\n"
        "{\n"
        "    " +
        componentType +
        " data[];\n"
        "} inBuffer;\n"
        "\n" +
        constructVec4 +
        "\n"
        "void main(void)\n"
        "{\n"
        "    int gx = int(gl_GlobalInvocationID.x);\n"
        "    int gy = int(gl_GlobalInvocationID.y);\n"
        "    int gz = int(gl_GlobalInvocationID.z);\n"
        "    uint index = gx + (gy * gl_NumWorkGroups.x) + (gz *gl_NumWorkGroups.x * gl_NumWorkGroups.y);\n"
        "    imageStore(u_resultImage, " +
        imageInCoord +
        ", TOVEC4(inBuffer.data[index]));\n"
        "}\n";

    const string swizzle = (format.type == tcu::TextureFormat::HALF_FLOAT) ?
                               (tcu::getNumUsedChannels(format.order) == 4 ? "" : ".xy") :
                               ".x";

    const string readShader =
        "#version 450\n" + extensions + "precision highp " + shaderImageTypeStr +
        ";\n"
        "\n"
        "layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;\n"
        "layout (" +
        shaderImageFormatStr + ", binding=0) coherent uniform " + shaderImageTypeStr +
        " u_resultImage;\n"
        "\n"
        "layout(std430, binding = 1) buffer outputBuffer\n"
        "{\n"
        "    " +
        componentType +
        " data[];\n"
        "} outBuffer;\n"
        "\n"
        "void main(void)\n"
        "{\n"
        "    int gx = int(gl_GlobalInvocationID.x);\n"
        "    int gy = int(gl_GlobalInvocationID.y);\n"
        "    int gz = int(gl_GlobalInvocationID.z);\n"
        "    uint index = gx + (gy * gl_NumWorkGroups.x) + (gz *gl_NumWorkGroups.x * gl_NumWorkGroups.y);\n"
        "    outBuffer.data[index] = " +
        componentType + "(imageLoad(u_resultImage, " + imageInCoord + ")" + swizzle +
        ");\n"
        "}\n";

    if ((imageType != IMAGE_TYPE_1D) && (imageType != IMAGE_TYPE_1D_ARRAY) && (imageType != IMAGE_TYPE_BUFFER))
    {
        const string readShaderResidency =
            "#version 450\n"
            "#extension GL_ARB_sparse_texture2 : require\n" +
            extensions + "precision highp " + shaderImageTypeStr +
            ";\n"
            "\n"
            "layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;\n"
            "layout (" +
            shaderImageFormatStr + ", binding=0) coherent uniform " + shaderImageTypeStr +
            " u_resultImage;\n"
            "\n"
            "layout(std430, binding = 1) buffer outputBuffer\n"
            "{\n"
            "    " +
            componentType +
            " data[];\n"
            "} outBuffer;\n"
            "\n"
            "void main(void)\n"
            "{\n"
            "    int gx = int(gl_GlobalInvocationID.x);\n"
            "    int gy = int(gl_GlobalInvocationID.y);\n"
            "    int gz = int(gl_GlobalInvocationID.z);\n"
            "    uint index = gx + (gy * gl_NumWorkGroups.x) + (gz *gl_NumWorkGroups.x * gl_NumWorkGroups.y);\n"
            "    outBuffer.data[index] = " +
            componentType + "(imageLoad(u_resultImage, " + imageInCoord + ")" + swizzle +
            ");\n"
            "    " +
            vec4Type +
            " sparseValue;\n"
            "    sparseImageLoadARB(u_resultImage, " +
            imageInCoord +
            ", sparseValue);\n"
            "    if (outBuffer.data[index] != " +
            componentType +
            "(sparseValue))\n"
            "        outBuffer.data[index] = " +
            componentType +
            "(1234);\n"
            "}\n";

        sourceCollections.glslSources.add("readShaderResidency")
            << glu::ComputeSource(readShaderResidency.c_str())
            << vk::ShaderBuildOptions(sourceCollections.usedVulkanVersion, vk::SPIRV_VERSION_1_3, 0u);
    }

    sourceCollections.glslSources.add("fillShader")
        << glu::ComputeSource(fillShader.c_str())
        << vk::ShaderBuildOptions(sourceCollections.usedVulkanVersion, vk::SPIRV_VERSION_1_3, 0u);
    sourceCollections.glslSources.add("readShader")
        << glu::ComputeSource(readShader.c_str())
        << vk::ShaderBuildOptions(sourceCollections.usedVulkanVersion, vk::SPIRV_VERSION_1_3, 0u);
}

//! Prepare the initial data for the image
static void initDataForImage(const VkDevice device, const DeviceInterface &deviceInterface, const TextureFormat &format,
                             const AtomicOperation operation, const tcu::UVec3 &gridSize, BufferWithMemory &buffer)
{
    Allocation &bufferAllocation = buffer.getAllocation();
    const VkFormat imageFormat   = mapTextureFormat(format);
    tcu::PixelBufferAccess pixelBuffer(format, gridSize.x(), gridSize.y(), gridSize.z(), bufferAllocation.getHostPtr());

    if (imageFormat == VK_FORMAT_R64_UINT || imageFormat == VK_FORMAT_R64_SINT)
    {
        const int64_t initialValue(getOperationInitialValue<int64_t>(operation));

        for (uint32_t z = 0; z < gridSize.z(); z++)
            for (uint32_t y = 0; y < gridSize.y(); y++)
                for (uint32_t x = 0; x < gridSize.x(); x++)
                {
                    *((int64_t *)pixelBuffer.getPixelPtr(x, y, z)) = initialValue;
                }
    }
    else
    {
        const tcu::IVec4 initialValue(getOperationInitialValue<int32_t>(operation));

        for (uint32_t z = 0; z < gridSize.z(); z++)
            for (uint32_t y = 0; y < gridSize.y(); y++)
                for (uint32_t x = 0; x < gridSize.x(); x++)
                {
                    pixelBuffer.setPixel(initialValue, x, y, z);
                }
    }

    flushAlloc(deviceInterface, device, bufferAllocation);
}

void commonCheckSupport(Context &context, const tcu::TextureFormat &tcuFormat, VkImageTiling tiling,
                        ImageType imageType, const tcu::UVec3 &imageSize, AtomicOperation operation, bool useTransfer,
                        ShaderReadType readType, ImageBackingType backingType)
{
    const VkFormat format       = mapTextureFormat(tcuFormat);
    const VkImageType vkImgType = mapImageType(imageType);
    const VkFormatFeatureFlags texelBufferSupport =
        (VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT | VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_ATOMIC_BIT);

    const auto &vki           = context.getInstanceInterface();
    const auto physicalDevice = context.getPhysicalDevice();
    const auto usageFlags     = getUsageFlags(useTransfer);

    VkImageFormatProperties vkImageFormatProperties;
    const auto result = vki.getPhysicalDeviceImageFormatProperties(physicalDevice, format, vkImgType, tiling,
                                                                   usageFlags, 0, &vkImageFormatProperties);
    if (result != VK_SUCCESS)
    {
        if (result == VK_ERROR_FORMAT_NOT_SUPPORTED)
            TCU_THROW(NotSupportedError, "Format unsupported for tiling");
        else
            TCU_FAIL("vkGetPhysicalDeviceImageFormatProperties returned unexpected error");
    }

    if (vkImageFormatProperties.maxArrayLayers < (uint32_t)getNumLayers(imageType, imageSize))
    {
        TCU_THROW(NotSupportedError, "This format and tiling combination does not support this number of aray layers");
    }

    const VkFormatProperties formatProperties =
        getPhysicalDeviceFormatProperties(context.getInstanceInterface(), context.getPhysicalDevice(), format);
    if ((imageType == IMAGE_TYPE_BUFFER) &&
        ((formatProperties.bufferFeatures & texelBufferSupport) != texelBufferSupport))
        TCU_THROW(NotSupportedError, "Atomic storage texel buffers not supported");

    const VkFormatFeatureFlags requiredFeaturesLinear =
        (VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT);
    if (tiling == vk::VK_IMAGE_TILING_LINEAR &&
        ((formatProperties.linearTilingFeatures & requiredFeaturesLinear) != requiredFeaturesLinear))
    {
        TCU_THROW(NotSupportedError, "Format doesn't support atomic storage with linear tiling");
    }

    if (imageType == IMAGE_TYPE_CUBE_ARRAY)
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_IMAGE_CUBE_ARRAY);

#ifndef CTS_USES_VULKANSC
    if (backingType == ImageBackingType::SPARSE)
    {
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SPARSE_BINDING);

        switch (vkImgType)
        {
        case VK_IMAGE_TYPE_2D:
            context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SPARSE_RESIDENCY_IMAGE2D);
            break;
        case VK_IMAGE_TYPE_3D:
            context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SPARSE_RESIDENCY_IMAGE3D);
            break;
        default:
            DE_ASSERT(false);
            break;
        }

        if (!checkSparseImageFormatSupport(context.getPhysicalDevice(), context.getInstanceInterface(), format,
                                           vkImgType, VK_SAMPLE_COUNT_1_BIT, usageFlags, tiling))
            TCU_THROW(NotSupportedError, "Format does not support sparse images");
    }
#endif // CTS_USES_VULKANSC

#ifndef CTS_USES_VULKANSC
    if (format == VK_FORMAT_R16G16_SFLOAT || format == VK_FORMAT_R16G16B16A16_SFLOAT)
    {
        context.requireDeviceFunctionality("VK_NV_shader_atomic_float16_vector");

        const VkFormatFeatureFlags requiredFeatures =
            (VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT);

        if (!context.getShaderAtomicFloat16VectorFeaturesNV().shaderFloat16VectorAtomics)
            TCU_THROW(NotSupportedError, "shaderFloat16VectorAtomics not supported");

        if ((formatProperties.optimalTilingFeatures & requiredFeatures) != requiredFeatures)
            TCU_FAIL("Mandatory format features not supported");
    }
    else
#endif // CTS_USES_VULKANSC
        if (isFloatFormat(format))
        {
            context.requireDeviceFunctionality("VK_EXT_shader_atomic_float");

            const VkFormatFeatureFlags requiredFeatures =
                (VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT);
            const auto &atomicFloatFeatures = context.getShaderAtomicFloatFeaturesEXT();

            if (!atomicFloatFeatures.shaderImageFloat32Atomics)
                TCU_THROW(NotSupportedError, "shaderImageFloat32Atomics not supported");

            if ((operation == ATOMIC_OPERATION_ADD) && !atomicFloatFeatures.shaderImageFloat32AtomicAdd)
                TCU_THROW(NotSupportedError, "shaderImageFloat32AtomicAdd not supported");

            if (operation == ATOMIC_OPERATION_MIN || operation == ATOMIC_OPERATION_MAX)
            {
                context.requireDeviceFunctionality("VK_EXT_shader_atomic_float2");
#ifndef CTS_USES_VULKANSC
                if (!context.getShaderAtomicFloat2FeaturesEXT().shaderImageFloat32AtomicMinMax)
                {
                    TCU_THROW(NotSupportedError, "shaderImageFloat32AtomicMinMax not supported");
                }
#endif // CTS_USES_VULKANSC
            }

            if ((formatProperties.optimalTilingFeatures & requiredFeatures) != requiredFeatures)
                TCU_FAIL("Required format feature bits not supported");

            if (backingType == ImageBackingType::SPARSE)
            {
                if (!atomicFloatFeatures.sparseImageFloat32Atomics)
                    TCU_THROW(NotSupportedError, "sparseImageFloat32Atomics not supported");

                if (operation == ATOMIC_OPERATION_ADD && !atomicFloatFeatures.sparseImageFloat32AtomicAdd)
                    TCU_THROW(NotSupportedError, "sparseImageFloat32AtomicAdd not supported");
            }
        }
        else if (format == VK_FORMAT_R64_UINT || format == VK_FORMAT_R64_SINT)
        {
            context.requireDeviceFunctionality("VK_EXT_shader_image_atomic_int64");

            const VkFormatFeatureFlags requiredFeatures =
                (VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT);
            const auto &atomicInt64Features = context.getShaderImageAtomicInt64FeaturesEXT();

            if (!atomicInt64Features.shaderImageInt64Atomics)
                TCU_THROW(NotSupportedError, "shaderImageInt64Atomics not supported");

            if (backingType == ImageBackingType::SPARSE && !atomicInt64Features.sparseImageInt64Atomics)
                TCU_THROW(NotSupportedError, "sparseImageInt64Atomics not supported");

            if ((formatProperties.optimalTilingFeatures & requiredFeatures) != requiredFeatures)
                TCU_FAIL("Mandatory format features not supported");
        }

    if (useTransfer)
    {
        const VkFormatFeatureFlags transferFeatures =
            (VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT);
        if ((formatProperties.optimalTilingFeatures & transferFeatures) != transferFeatures)
            TCU_THROW(NotSupportedError, "Transfer features not supported for this format");
    }

    if (readType == ShaderReadType::SPARSE)
    {
        DE_ASSERT(imageType != IMAGE_TYPE_1D && imageType != IMAGE_TYPE_1D_ARRAY && imageType != IMAGE_TYPE_BUFFER);
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SHADER_RESOURCE_RESIDENCY);
    }
}

class BinaryAtomicEndResultCase : public vkt::TestCase
{
public:
    BinaryAtomicEndResultCase(tcu::TestContext &testCtx, const string &name, const ImageType imageType,
                              const tcu::UVec3 &imageSize, const tcu::TextureFormat &format, const VkImageTiling tiling,
                              const AtomicOperation operation, const bool useTransfer,
                              const ShaderReadType shaderReadType, const ImageBackingType backingType,
                              const glu::GLSLVersion glslVersion);

    void initPrograms(SourceCollections &sourceCollections) const;
    TestInstance *createInstance(Context &context) const;
    virtual void checkSupport(Context &context) const;

private:
    const ImageType m_imageType;
    const tcu::UVec3 m_imageSize;
    const tcu::TextureFormat m_format;
    const VkImageTiling m_tiling;
    const AtomicOperation m_operation;
    const bool m_useTransfer;
    const ShaderReadType m_readType;
    const ImageBackingType m_backingType;
    const glu::GLSLVersion m_glslVersion;
};

BinaryAtomicEndResultCase::BinaryAtomicEndResultCase(tcu::TestContext &testCtx, const string &name,
                                                     const ImageType imageType, const tcu::UVec3 &imageSize,
                                                     const tcu::TextureFormat &format, const VkImageTiling tiling,
                                                     const AtomicOperation operation, const bool useTransfer,
                                                     const ShaderReadType shaderReadType,
                                                     const ImageBackingType backingType,
                                                     const glu::GLSLVersion glslVersion)
    : TestCase(testCtx, name)
    , m_imageType(imageType)
    , m_imageSize(imageSize)
    , m_format(format)
    , m_tiling(tiling)
    , m_operation(operation)
    , m_useTransfer(useTransfer)
    , m_readType(shaderReadType)
    , m_backingType(backingType)
    , m_glslVersion(glslVersion)
{
}

void BinaryAtomicEndResultCase::checkSupport(Context &context) const
{
    commonCheckSupport(context, m_format, m_tiling, m_imageType, m_imageSize, m_operation, m_useTransfer, m_readType,
                       m_backingType);
}

void BinaryAtomicEndResultCase::initPrograms(SourceCollections &sourceCollections) const
{
    const VkFormat imageFormat    = mapTextureFormat(m_format);
    const uint32_t componentWidth = getFormatComponentWidth(imageFormat, 0);
    const bool intFormat          = isIntFormat(imageFormat);
    const bool uintFormat         = isUintFormat(imageFormat);
    const bool floatFormat        = isFloatFormat(imageFormat);
    const string type             = getComponentTypeStr(m_format, componentWidth, intFormat, uintFormat, floatFormat);
    const string vec4Type         = getVec4TypeStr(componentWidth, intFormat, uintFormat, floatFormat);

    if (!m_useTransfer)
    {
        AddFillReadShader(sourceCollections, m_imageType, m_format, type, vec4Type);
    }

    if (isSpirvAtomicOperation(m_operation))
    {
        const CaseVariant caseVariant{m_imageType, m_format.order, m_format.type, CaseVariant::CHECK_TYPE_END_RESULTS};
        const tcu::StringTemplate shaderTemplate{getSpirvAtomicOpShader(caseVariant)};
        std::map<std::string, std::string> specializations;

        specializations["OPNAME"] = getSpirvAtomicOpName(m_operation);
        if (isSpirvAtomicNoLastArgOp(m_operation))
            specializations["LASTARG"] = "";

        sourceCollections.spirvAsmSources.add(m_name) << shaderTemplate.specialize(specializations);
    }
    else
    {
        const string versionDecl = glu::getGLSLVersionDeclaration(m_glslVersion);

        const UVec3 gridSize     = getShaderGridSize(m_imageType, m_imageSize);
        const string atomicCoord = getCoordStr(m_imageType, "gx % " + toString(gridSize.x()), "gy", "gz");

        const string atomicArgExpr =
            type +
            getAtomicFuncArgumentShaderStr(m_format, m_operation, "gx", "gy", "gz",
                                           IVec3(NUM_INVOCATIONS_PER_PIXEL * gridSize.x(), gridSize.y(), gridSize.z()));

        const string compareExchangeStr = (m_operation == ATOMIC_OPERATION_COMPARE_EXCHANGE) ?
                                              (componentWidth == 64 ? ", 820338753304" : ", 18") +
                                                  string(uintFormat ? "u" : "") +
                                                  string(componentWidth == 64 ? "l" : "") :
                                              "";
        const string atomicInvocation   = getAtomicOperationShaderFuncName(m_operation) + "(u_resultImage, " +
                                        atomicCoord + compareExchangeStr + ", " + atomicArgExpr + ")";
        const string shaderImageFormatStr = getShaderImageFormatQualifier(m_format);
        const string shaderImageTypeStr   = getShaderImageType(m_format, m_imageType);
        const string extensions           = "#extension GL_EXT_shader_atomic_float : enable\n"
                                            "#extension GL_EXT_shader_atomic_float2 : enable\n"
                                            "#extension GL_KHR_memory_scope_semantics : enable\n"
                                            "#extension GL_EXT_shader_explicit_arithmetic_types_float16 : enable\n"
                                            "#extension GL_NV_shader_atomic_fp16_vector : enable\n";

        string source = versionDecl + "\n" + extensions + "\n";

        if (64 == componentWidth)
        {
            source += "#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require\n"
                      "#extension GL_EXT_shader_image_int64 : require\n";
        }

        source += "precision highp " + shaderImageTypeStr +
                  ";\n"
                  "\n"
                  "layout (local_size_x = 1, local_size_y = 1, local_size_z = 1) in;\n"
                  "layout (" +
                  shaderImageFormatStr + ", binding=0) coherent uniform " + shaderImageTypeStr +
                  " u_resultImage;\n"
                  "\n"
                  "void main (void)\n"
                  "{\n"
                  "    int gx = int(gl_GlobalInvocationID.x);\n"
                  "    int gy = int(gl_GlobalInvocationID.y);\n"
                  "    int gz = int(gl_GlobalInvocationID.z);\n"
                  "    " +
                  atomicInvocation +
                  ";\n"
                  "}\n";

        sourceCollections.glslSources.add(m_name) << glu::ComputeSource(source.c_str());
    }
}

class BinaryAtomicIntermValuesCase : public vkt::TestCase
{
public:
    BinaryAtomicIntermValuesCase(tcu::TestContext &testCtx, const string &name, const ImageType imageType,
                                 const tcu::UVec3 &imageSize, const tcu::TextureFormat &format,
                                 const VkImageTiling tiling, const AtomicOperation operation, const bool useTransfer,
                                 const ShaderReadType shaderReadType, const ImageBackingType backingType,
                                 const glu::GLSLVersion glslVersion);

    void initPrograms(SourceCollections &sourceCollections) const;
    TestInstance *createInstance(Context &context) const;
    virtual void checkSupport(Context &context) const;

private:
    const ImageType m_imageType;
    const tcu::UVec3 m_imageSize;
    const tcu::TextureFormat m_format;
    const VkImageTiling m_tiling;
    const AtomicOperation m_operation;
    const bool m_useTransfer;
    const ShaderReadType m_readType;
    const ImageBackingType m_backingType;
    const glu::GLSLVersion m_glslVersion;
};

BinaryAtomicIntermValuesCase::BinaryAtomicIntermValuesCase(
    TestContext &testCtx, const string &name, const ImageType imageType, const tcu::UVec3 &imageSize,
    const TextureFormat &format, const VkImageTiling tiling, const AtomicOperation operation, const bool useTransfer,
    const ShaderReadType shaderReadType, const ImageBackingType backingType, const glu::GLSLVersion glslVersion)
    : TestCase(testCtx, name)
    , m_imageType(imageType)
    , m_imageSize(imageSize)
    , m_format(format)
    , m_tiling(tiling)
    , m_operation(operation)
    , m_useTransfer(useTransfer)
    , m_readType(shaderReadType)
    , m_backingType(backingType)
    , m_glslVersion(glslVersion)
{
}

void BinaryAtomicIntermValuesCase::checkSupport(Context &context) const
{
    commonCheckSupport(context, m_format, m_tiling, m_imageType, m_imageSize, m_operation, m_useTransfer, m_readType,
                       m_backingType);
}

void BinaryAtomicIntermValuesCase::initPrograms(SourceCollections &sourceCollections) const
{
    const VkFormat imageFormat    = mapTextureFormat(m_format);
    const uint32_t componentWidth = getFormatComponentWidth(imageFormat, 0);
    const bool intFormat          = isIntFormat(imageFormat);
    const bool uintFormat         = isUintFormat(imageFormat);
    const bool floatFormat        = isFloatFormat(imageFormat);
    const string type             = getComponentTypeStr(m_format, componentWidth, intFormat, uintFormat, floatFormat);
    const string vec4Type         = getVec4TypeStr(componentWidth, intFormat, uintFormat, floatFormat);

    if (!m_useTransfer)
    {
        AddFillReadShader(sourceCollections, m_imageType, m_format, type, vec4Type);
    }

    if (isSpirvAtomicOperation(m_operation))
    {
        const CaseVariant caseVariant{m_imageType, m_format.order, m_format.type,
                                      CaseVariant::CHECK_TYPE_INTERMEDIATE_RESULTS};
        const tcu::StringTemplate shaderTemplate{getSpirvAtomicOpShader(caseVariant)};
        std::map<std::string, std::string> specializations;

        specializations["OPNAME"] = getSpirvAtomicOpName(m_operation);
        if (isSpirvAtomicNoLastArgOp(m_operation))
            specializations["LASTARG"] = "";

        sourceCollections.spirvAsmSources.add(m_name) << shaderTemplate.specialize(specializations);
    }
    else
    {
        const string versionDecl     = glu::getGLSLVersionDeclaration(m_glslVersion);
        const UVec3 gridSize         = getShaderGridSize(m_imageType, m_imageSize);
        const string atomicCoord     = getCoordStr(m_imageType, "gx % " + toString(gridSize.x()), "gy", "gz");
        const string invocationCoord = getCoordStr(m_imageType, "gx", "gy", "gz");
        const string atomicArgExpr =
            type +
            getAtomicFuncArgumentShaderStr(m_format, m_operation, "gx", "gy", "gz",
                                           IVec3(NUM_INVOCATIONS_PER_PIXEL * gridSize.x(), gridSize.y(), gridSize.z()));

        const string compareExchangeStr = (m_operation == ATOMIC_OPERATION_COMPARE_EXCHANGE) ?
                                              (componentWidth == 64 ? ", 820338753304" : ", 18") +
                                                  string(uintFormat ? "u" : "") +
                                                  string(componentWidth == 64 ? "l" : "") :
                                              "";
        const string atomicInvocation   = getAtomicOperationShaderFuncName(m_operation) + "(u_resultImage, " +
                                        atomicCoord + compareExchangeStr + ", " + atomicArgExpr + ")";
        const string shaderImageFormatStr = getShaderImageFormatQualifier(m_format);
        const string shaderImageTypeStr   = getShaderImageType(m_format, m_imageType);
        const string extensions           = "#extension GL_EXT_shader_atomic_float : enable\n"
                                            "#extension GL_EXT_shader_atomic_float2 : enable\n"
                                            "#extension GL_KHR_memory_scope_semantics : enable\n"
                                            "#extension GL_EXT_shader_explicit_arithmetic_types_float16 : enable\n"
                                            "#extension GL_NV_shader_atomic_fp16_vector : enable\n";

        string source = versionDecl + "\n" + extensions +
                        "\n"
                        "\n";

        if (64 == componentWidth)
        {
            source += "#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require\n"
                      "#extension GL_EXT_shader_image_int64 : require\n";
        }

        const string constructVec4 =
            (m_format.type == tcu::TextureFormat::HALF_FLOAT && tcu::getNumUsedChannels(m_format.order) == 2) ?
                "#define TOVEC4(x) " + vec4Type + "(x, 0, 0)\n" :
                "#define TOVEC4(x) " + vec4Type + "(x)\n";

        source += "precision highp " + shaderImageTypeStr +
                  "; \n"
                  "layout (local_size_x = 1, local_size_y = 1, local_size_z = 1) in;\n"
                  "layout (" +
                  shaderImageFormatStr + ", binding=0) coherent uniform " + shaderImageTypeStr +
                  " u_resultImage;\n"
                  "layout (" +
                  shaderImageFormatStr + ", binding=1) writeonly uniform " + shaderImageTypeStr +
                  " u_intermValuesImage;\n"
                  "\n" +
                  constructVec4 +
                  "\n"
                  "void main (void)\n"
                  "{\n"
                  "    int gx = int(gl_GlobalInvocationID.x);\n"
                  "    int gy = int(gl_GlobalInvocationID.y);\n"
                  "    int gz = int(gl_GlobalInvocationID.z);\n"
                  "    imageStore(u_intermValuesImage, " +
                  invocationCoord + ", TOVEC4(" + atomicInvocation +
                  "));\n"
                  "}\n";

        sourceCollections.glslSources.add(m_name) << glu::ComputeSource(source.c_str());
    }
}

class BinaryAtomicInstanceBase : public vkt::TestInstance
{
public:
    BinaryAtomicInstanceBase(Context &context, const string &name, const ImageType imageType,
                             const tcu::UVec3 &imageSize, const TextureFormat &format, const VkImageTiling tiling,
                             const AtomicOperation operation, const bool useTransfer,
                             const ShaderReadType shaderReadType, const ImageBackingType backingType);

    tcu::TestStatus iterate(void);

    virtual uint32_t getOutputBufferSize(void) const = 0;

    virtual void prepareResources(const bool useTransfer)     = 0;
    virtual void prepareDescriptors(const bool isTexelBuffer) = 0;

    virtual void commandsBeforeCompute(const VkCommandBuffer cmdBuffer) const            = 0;
    virtual void commandsAfterCompute(const VkCommandBuffer cmdBuffer, const VkPipeline pipeline,
                                      const VkPipelineLayout pipelineLayout, const VkDescriptorSet descriptorSet,
                                      const VkDeviceSize &range, const bool useTransfer) = 0;

    virtual bool verifyResult(Allocation &outputBufferAllocation, const bool is64Bit) const = 0;

protected:
    void shaderFillImage(const VkCommandBuffer cmdBuffer, const VkBuffer &buffer, const VkPipeline pipeline,
                         const VkPipelineLayout pipelineLayout, const VkDescriptorSet descriptorSet,
                         const VkDeviceSize &range, const tcu::UVec3 &gridSize);

    void createImageAndView(VkFormat imageFormat, const tcu::UVec3 &imageExent, bool useTransfer,
                            de::MovePtr<Image> &imagePtr, Move<VkImageView> &imageViewPtr);

    void createImageResources(const VkFormat &imageFormat, const bool useTransfer);

    const string m_name;
    const ImageType m_imageType;
    const tcu::UVec3 m_imageSize;
    const TextureFormat m_format;
    const VkImageTiling m_tiling;
    const AtomicOperation m_operation;
    const bool m_useTransfer;
    const ShaderReadType m_readType;
    const ImageBackingType m_backingType;

    de::MovePtr<BufferWithMemory> m_inputBuffer;
    de::MovePtr<BufferWithMemory> m_outputBuffer;
    Move<VkBufferView> m_descResultBufferView;
    Move<VkBufferView> m_descIntermResultsBufferView;
    Move<VkDescriptorPool> m_descriptorPool;
    Move<VkDescriptorSetLayout> m_descriptorSetLayout;
    Move<VkDescriptorSet> m_descriptorSet;

    Move<VkDescriptorSetLayout> m_descriptorSetLayoutNoTransfer;
    Move<VkDescriptorPool> m_descriptorPoolNoTransfer;

    de::MovePtr<Image> m_resultImage;
    Move<VkImageView> m_resultImageView;

    std::vector<VkSemaphore> m_waitSemaphores;
};

BinaryAtomicInstanceBase::BinaryAtomicInstanceBase(Context &context, const string &name, const ImageType imageType,
                                                   const tcu::UVec3 &imageSize, const TextureFormat &format,
                                                   const VkImageTiling tiling, const AtomicOperation operation,
                                                   const bool useTransfer, const ShaderReadType shaderReadType,
                                                   const ImageBackingType backingType)
    : vkt::TestInstance(context)
    , m_name(name)
    , m_imageType(imageType)
    , m_imageSize(imageSize)
    , m_format(format)
    , m_tiling(tiling)
    , m_operation(operation)
    , m_useTransfer(useTransfer)
    , m_readType(shaderReadType)
    , m_backingType(backingType)
{
}

tcu::TestStatus BinaryAtomicInstanceBase::iterate(void)
{
    const VkDevice device                  = m_context.getDevice();
    const DeviceInterface &deviceInterface = m_context.getDeviceInterface();
    const VkQueue queue                    = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex        = m_context.getUniversalQueueFamilyIndex();
    Allocator &allocator                   = m_context.getDefaultAllocator();
    const VkDeviceSize imageSizeInBytes    = tcu::getPixelSize(m_format) * getNumPixels(m_imageType, m_imageSize);
    const VkDeviceSize outBuffSizeInBytes  = getOutputBufferSize();
    const VkFormat imageFormat             = mapTextureFormat(m_format);
    const bool isTexelBuffer               = (m_imageType == IMAGE_TYPE_BUFFER);

    if (!isTexelBuffer)
    {
        createImageResources(imageFormat, m_useTransfer);
    }

    tcu::UVec3 gridSize = getShaderGridSize(m_imageType, m_imageSize);

    //Prepare the buffer with the initial data for the image
    m_inputBuffer = de::MovePtr<BufferWithMemory>(new BufferWithMemory(
        deviceInterface, device, allocator,
        makeBufferCreateInfo(imageSizeInBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                   (isTexelBuffer ? VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT :
                                                                    static_cast<VkBufferUsageFlagBits>(0u))),
        MemoryRequirement::HostVisible));

    // Fill in buffer with initial data used for image.
    initDataForImage(device, deviceInterface, m_format, m_operation, gridSize, *m_inputBuffer);

    // Create a buffer to store shader output copied from result image
    m_outputBuffer = de::MovePtr<BufferWithMemory>(new BufferWithMemory(
        deviceInterface, device, allocator,
        makeBufferCreateInfo(outBuffSizeInBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                     (isTexelBuffer ? VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT :
                                                                      static_cast<VkBufferUsageFlagBits>(0u))),
        MemoryRequirement::HostVisible));

    if (!isTexelBuffer)
    {
        prepareResources(m_useTransfer);
    }

    prepareDescriptors(isTexelBuffer);

    Move<VkDescriptorSet> descriptorSetFillImage;
    Move<VkShaderModule> shaderModuleFillImage;
    Move<VkPipelineLayout> pipelineLayoutFillImage;
    Move<VkPipeline> pipelineFillImage;

    Move<VkDescriptorSet> descriptorSetReadImage;
    Move<VkShaderModule> shaderModuleReadImage;
    Move<VkPipelineLayout> pipelineLayoutReadImage;
    Move<VkPipeline> pipelineReadImage;

    if (!m_useTransfer)
    {
        m_descriptorSetLayoutNoTransfer =
            DescriptorSetLayoutBuilder()
                .addSingleBinding(
                    (isTexelBuffer ? VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
                    VK_SHADER_STAGE_COMPUTE_BIT)
                .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
                .build(deviceInterface, device);

        m_descriptorPoolNoTransfer =
            DescriptorPoolBuilder()
                .addType((isTexelBuffer ? VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
                         2)
                .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2)
                .build(deviceInterface, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 2u);

        descriptorSetFillImage =
            makeDescriptorSet(deviceInterface, device, *m_descriptorPoolNoTransfer, *m_descriptorSetLayoutNoTransfer);

        descriptorSetReadImage =
            makeDescriptorSet(deviceInterface, device, *m_descriptorPoolNoTransfer, *m_descriptorSetLayoutNoTransfer);

        shaderModuleFillImage =
            createShaderModule(deviceInterface, device, m_context.getBinaryCollection().get("fillShader"), 0);
        pipelineLayoutFillImage = makePipelineLayout(deviceInterface, device, *m_descriptorSetLayoutNoTransfer);
        pipelineFillImage =
            makeComputePipeline(deviceInterface, device, *pipelineLayoutFillImage, *shaderModuleFillImage);

        if (m_readType == ShaderReadType::SPARSE)
        {
            shaderModuleReadImage = createShaderModule(deviceInterface, device,
                                                       m_context.getBinaryCollection().get("readShaderResidency"), 0);
        }
        else
        {
            shaderModuleReadImage =
                createShaderModule(deviceInterface, device, m_context.getBinaryCollection().get("readShader"), 0);
        }
        pipelineLayoutReadImage = makePipelineLayout(deviceInterface, device, *m_descriptorSetLayoutNoTransfer);
        pipelineReadImage =
            makeComputePipeline(deviceInterface, device, *pipelineLayoutFillImage, *shaderModuleReadImage);
    }

    // Create pipeline
    const Unique<VkShaderModule> shaderModule(
        createShaderModule(deviceInterface, device, m_context.getBinaryCollection().get(m_name), 0));
    const Unique<VkPipelineLayout> pipelineLayout(makePipelineLayout(deviceInterface, device, *m_descriptorSetLayout));
    const Unique<VkPipeline> pipeline(makeComputePipeline(deviceInterface, device, *pipelineLayout, *shaderModule));

    // Create command buffer
    const Unique<VkCommandPool> cmdPool(
        createCommandPool(deviceInterface, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(deviceInterface, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));

    beginCommandBuffer(deviceInterface, *cmdBuffer);

    if (!isTexelBuffer)
    {
        if (m_useTransfer)
        {
            const vector<VkBufferImageCopy> bufferImageCopy(
                1, makeBufferImageCopy(makeExtent3D(getLayerSize(m_imageType, m_imageSize)),
                                       getNumLayers(m_imageType, m_imageSize)));
            copyBufferToImage(deviceInterface, *cmdBuffer, *(*m_inputBuffer), imageSizeInBytes, bufferImageCopy,
                              VK_IMAGE_ASPECT_COLOR_BIT, 1, getNumLayers(m_imageType, m_imageSize),
                              m_resultImage->get(), VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        }
        else
        {
            shaderFillImage(*cmdBuffer, *(*m_inputBuffer), *pipelineFillImage, *pipelineLayoutFillImage,
                            *descriptorSetFillImage, imageSizeInBytes, gridSize);
        }
        commandsBeforeCompute(*cmdBuffer);
    }

    deviceInterface.cmdBindPipeline(*cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
    deviceInterface.cmdBindDescriptorSets(*cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *pipelineLayout, 0u, 1u,
                                          &m_descriptorSet.get(), 0u, nullptr);

    deviceInterface.cmdDispatch(*cmdBuffer, NUM_INVOCATIONS_PER_PIXEL * gridSize.x(), gridSize.y(), gridSize.z());

    commandsAfterCompute(*cmdBuffer, *pipelineReadImage, *pipelineLayoutReadImage, *descriptorSetReadImage,
                         outBuffSizeInBytes, m_useTransfer);

    const VkBufferMemoryBarrier outputBufferPreHostReadBarrier = makeBufferMemoryBarrier(
        ((m_useTransfer || isTexelBuffer) ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_SHADER_WRITE_BIT),
        VK_ACCESS_HOST_READ_BIT, m_outputBuffer->get(), 0ull, outBuffSizeInBytes);

    deviceInterface.cmdPipelineBarrier(
        *cmdBuffer,
        ((m_useTransfer || isTexelBuffer) ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT),
        VK_PIPELINE_STAGE_HOST_BIT, false, 0u, nullptr, 1u, &outputBufferPreHostReadBarrier, 0u, nullptr);

    endCommandBuffer(deviceInterface, *cmdBuffer);

    std::vector<VkPipelineStageFlags> waitStages(m_waitSemaphores.size(), VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
    submitCommandsAndWait(deviceInterface, device, queue, *cmdBuffer, false, 1u,
                          static_cast<uint32_t>(m_waitSemaphores.size()), de::dataOrNull(m_waitSemaphores),
                          de::dataOrNull(waitStages));

    Allocation &outputBufferAllocation = m_outputBuffer->getAllocation();

    invalidateAlloc(deviceInterface, device, outputBufferAllocation);

    if (verifyResult(outputBufferAllocation, (imageFormat == VK_FORMAT_R64_UINT || imageFormat == VK_FORMAT_R64_SINT)))
        return tcu::TestStatus::pass("Comparison succeeded");
    else
        return tcu::TestStatus::fail("Comparison failed");
}

void BinaryAtomicInstanceBase::shaderFillImage(const VkCommandBuffer cmdBuffer, const VkBuffer &buffer,
                                               const VkPipeline pipeline, const VkPipelineLayout pipelineLayout,
                                               const VkDescriptorSet descriptorSet, const VkDeviceSize &range,
                                               const tcu::UVec3 &gridSize)
{
    const VkDevice device                  = m_context.getDevice();
    const DeviceInterface &deviceInterface = m_context.getDeviceInterface();
    const VkDescriptorImageInfo descResultImageInfo =
        makeDescriptorImageInfo(VK_NULL_HANDLE, *m_resultImageView, VK_IMAGE_LAYOUT_GENERAL);
    const VkDescriptorBufferInfo descResultBufferInfo = makeDescriptorBufferInfo(buffer, 0, range);
    const VkImageSubresourceRange subresourceRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, getNumLayers(m_imageType, m_imageSize));

    DescriptorSetUpdateBuilder()
        .writeSingle(descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u), VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                     &descResultImageInfo)
        .writeSingle(descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u),
                     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &descResultBufferInfo)
        .update(deviceInterface, device);

    const VkImageMemoryBarrier imageBarrierPre =
        makeImageMemoryBarrier(0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                               m_resultImage->get(), subresourceRange);

    deviceInterface.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                       VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, (VkDependencyFlags)0, 0, nullptr, 0,
                                       nullptr, 1, &imageBarrierPre);

    deviceInterface.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    deviceInterface.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0u, 1u,
                                          &descriptorSet, 0u, nullptr);

    deviceInterface.cmdDispatch(cmdBuffer, gridSize.x(), gridSize.y(), gridSize.z());

    const VkImageMemoryBarrier imageBarrierPost =
        makeImageMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                               VK_IMAGE_LAYOUT_GENERAL, m_resultImage->get(), subresourceRange);

    deviceInterface.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                       VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, (VkDependencyFlags)0, 0, nullptr, 0,
                                       nullptr, 1, &imageBarrierPost);
}

void BinaryAtomicInstanceBase::createImageAndView(VkFormat imageFormat, const tcu::UVec3 &imageExent, bool useTransfer,
                                                  de::MovePtr<Image> &imagePtr, Move<VkImageView> &imageViewPtr)
{
    const VkDevice device                  = m_context.getDevice();
    const DeviceInterface &deviceInterface = m_context.getDeviceInterface();
    Allocator &allocator                   = m_context.getDefaultAllocator();
    const VkImageUsageFlags usageFlags     = getUsageFlags(useTransfer);
    VkImageCreateFlags createFlags         = 0u;

    if (m_imageType == IMAGE_TYPE_CUBE || m_imageType == IMAGE_TYPE_CUBE_ARRAY)
        createFlags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;

    const auto numLayers = getNumLayers(m_imageType, m_imageSize);

    VkImageCreateInfo createInfo = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                             // const void* pNext;
        createFlags,                         // VkImageCreateFlags flags;
        mapImageType(m_imageType),           // VkImageType imageType;
        imageFormat,                         // VkFormat format;
        makeExtent3D(imageExent),            // VkExtent3D extent;
        1u,                                  // uint32_t mipLevels;
        numLayers,                           // uint32_t arrayLayers;
        VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits samples;
        m_tiling,                            // VkImageTiling tiling;
        usageFlags,                          // VkImageUsageFlags usage;
        VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode sharingMode;
        0u,                                  // uint32_t queueFamilyIndexCount;
        nullptr,                             // const uint32_t* pQueueFamilyIndices;
        VK_IMAGE_LAYOUT_UNDEFINED,           // VkImageLayout initialLayout;
    };

#ifndef CTS_USES_VULKANSC
    if (m_backingType == ImageBackingType::SPARSE)
    {
        const auto &vki               = m_context.getInstanceInterface();
        const auto physicalDevice     = m_context.getPhysicalDevice();
        const auto sparseQueue        = m_context.getSparseQueue();
        const auto sparseQueueIdx     = m_context.getSparseQueueFamilyIndex();
        const auto universalQIdx      = m_context.getUniversalQueueFamilyIndex();
        const uint32_t queueIndices[] = {universalQIdx, sparseQueueIdx};

        createInfo.flags |= (VK_IMAGE_CREATE_SPARSE_BINDING_BIT | VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT);

        if (sparseQueueIdx != universalQIdx)
        {
            createInfo.sharingMode           = VK_SHARING_MODE_CONCURRENT;
            createInfo.queueFamilyIndexCount = static_cast<uint32_t>(DE_LENGTH_OF_ARRAY(queueIndices));
            createInfo.pQueueFamilyIndices   = queueIndices;
        }

        const auto sparseImage =
            new SparseImage(deviceInterface, device, physicalDevice, vki, createInfo, sparseQueue, allocator, m_format);
        m_waitSemaphores.push_back(sparseImage->getSemaphore());
        imagePtr = de::MovePtr<Image>(sparseImage);
    }
    else
#endif // CTS_USES_VULKANSC
        imagePtr =
            de::MovePtr<Image>(new Image(deviceInterface, device, allocator, createInfo, MemoryRequirement::Any));

    const VkImageSubresourceRange subresourceRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, numLayers);

    imageViewPtr = makeImageView(deviceInterface, device, imagePtr->get(), mapImageViewType(m_imageType), imageFormat,
                                 subresourceRange);
}

void BinaryAtomicInstanceBase::createImageResources(const VkFormat &imageFormat, const bool useTransfer)
{
    //Create the image that is going to store results of atomic operations
    createImageAndView(imageFormat, getLayerSize(m_imageType, m_imageSize), useTransfer, m_resultImage,
                       m_resultImageView);
}

class BinaryAtomicEndResultInstance : public BinaryAtomicInstanceBase
{
public:
    BinaryAtomicEndResultInstance(Context &context, const string &name, const ImageType imageType,
                                  const tcu::UVec3 &imageSize, const TextureFormat &format, const VkImageTiling tiling,
                                  const AtomicOperation operation, const bool useTransfer,
                                  const ShaderReadType shaderReadType, const ImageBackingType backingType)
        : BinaryAtomicInstanceBase(context, name, imageType, imageSize, format, tiling, operation, useTransfer,
                                   shaderReadType, backingType)
    {
    }

    virtual uint32_t getOutputBufferSize(void) const;

    virtual void prepareResources(const bool useTransfer)
    {
        DE_UNREF(useTransfer);
    }
    virtual void prepareDescriptors(const bool isTexelBuffer);

    virtual void commandsBeforeCompute(const VkCommandBuffer) const
    {
    }
    virtual void commandsAfterCompute(const VkCommandBuffer cmdBuffer, const VkPipeline pipeline,
                                      const VkPipelineLayout pipelineLayout, const VkDescriptorSet descriptorSet,
                                      const VkDeviceSize &range, const bool useTransfer);

    virtual bool verifyResult(Allocation &outputBufferAllocation, const bool is64Bit) const;

protected:
    template <typename T>
    bool isValueCorrect(const T resultValue, int32_t x, int32_t y, int32_t z, const UVec3 &gridSize,
                        const IVec3 extendedGridSize) const;
};

uint32_t BinaryAtomicEndResultInstance::getOutputBufferSize(void) const
{
    return tcu::getPixelSize(m_format) * getNumPixels(m_imageType, m_imageSize);
}

void BinaryAtomicEndResultInstance::prepareDescriptors(const bool isTexelBuffer)
{
    const VkDescriptorType descriptorType =
        isTexelBuffer ? VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    const VkDevice device                  = m_context.getDevice();
    const DeviceInterface &deviceInterface = m_context.getDeviceInterface();

    m_descriptorSetLayout = DescriptorSetLayoutBuilder()
                                .addSingleBinding(descriptorType, VK_SHADER_STAGE_COMPUTE_BIT)
                                .build(deviceInterface, device);

    m_descriptorPool = DescriptorPoolBuilder()
                           .addType(descriptorType)
                           .build(deviceInterface, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);

    m_descriptorSet = makeDescriptorSet(deviceInterface, device, *m_descriptorPool, *m_descriptorSetLayout);

    if (isTexelBuffer)
    {
        m_descResultBufferView =
            makeBufferView(deviceInterface, device, *(*m_inputBuffer), mapTextureFormat(m_format), 0, VK_WHOLE_SIZE);

        DescriptorSetUpdateBuilder()
            .writeSingle(*m_descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u), descriptorType,
                         &(m_descResultBufferView.get()))
            .update(deviceInterface, device);
    }
    else
    {
        const VkDescriptorImageInfo descResultImageInfo =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *m_resultImageView, VK_IMAGE_LAYOUT_GENERAL);

        DescriptorSetUpdateBuilder()
            .writeSingle(*m_descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u), descriptorType,
                         &descResultImageInfo)
            .update(deviceInterface, device);
    }
}

void BinaryAtomicEndResultInstance::commandsAfterCompute(const VkCommandBuffer cmdBuffer, const VkPipeline pipeline,
                                                         const VkPipelineLayout pipelineLayout,
                                                         const VkDescriptorSet descriptorSet, const VkDeviceSize &range,
                                                         const bool useTransfer)
{
    const DeviceInterface &deviceInterface = m_context.getDeviceInterface();
    const VkImageSubresourceRange subresourceRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, getNumLayers(m_imageType, m_imageSize));
    const UVec3 layerSize = getLayerSize(m_imageType, m_imageSize);

    if (m_imageType == IMAGE_TYPE_BUFFER)
    {
        m_outputBuffer = m_inputBuffer;
    }
    else if (useTransfer)
    {
        const VkImageMemoryBarrier resultImagePostDispatchBarrier =
            makeImageMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_resultImage->get(), subresourceRange);

        deviceInterface.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                           VK_PIPELINE_STAGE_TRANSFER_BIT, false, 0u, nullptr, 0u, nullptr, 1u,
                                           &resultImagePostDispatchBarrier);

        const VkBufferImageCopy bufferImageCopyParams =
            makeBufferImageCopy(makeExtent3D(layerSize), getNumLayers(m_imageType, m_imageSize));

        deviceInterface.cmdCopyImageToBuffer(cmdBuffer, m_resultImage->get(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                             m_outputBuffer->get(), 1u, &bufferImageCopyParams);
    }
    else
    {
        const VkDevice device = m_context.getDevice();
        const VkDescriptorImageInfo descResultImageInfo =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *m_resultImageView, VK_IMAGE_LAYOUT_GENERAL);
        const VkDescriptorBufferInfo descResultBufferInfo = makeDescriptorBufferInfo(m_outputBuffer->get(), 0, range);

        DescriptorSetUpdateBuilder()
            .writeSingle(descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                         VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &descResultImageInfo)
            .writeSingle(descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u),
                         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &descResultBufferInfo)
            .update(deviceInterface, device);

        const VkImageMemoryBarrier resultImagePostDispatchBarrier =
            makeImageMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                                   VK_IMAGE_LAYOUT_GENERAL, m_resultImage->get(), subresourceRange);

        deviceInterface.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, false, 0u, nullptr, 0u, nullptr, 1u,
                                           &resultImagePostDispatchBarrier);

        deviceInterface.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        deviceInterface.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0u, 1u,
                                              &descriptorSet, 0u, nullptr);

        switch (m_imageType)
        {
        case IMAGE_TYPE_1D_ARRAY:
            deviceInterface.cmdDispatch(cmdBuffer, layerSize.x(), subresourceRange.layerCount, layerSize.z());
            break;
        case IMAGE_TYPE_2D_ARRAY:
        case IMAGE_TYPE_CUBE:
        case IMAGE_TYPE_CUBE_ARRAY:
            deviceInterface.cmdDispatch(cmdBuffer, layerSize.x(), layerSize.y(), subresourceRange.layerCount);
            break;
        default:
            deviceInterface.cmdDispatch(cmdBuffer, layerSize.x(), layerSize.y(), layerSize.z());
            break;
        }
    }
}

bool BinaryAtomicEndResultInstance::verifyResult(Allocation &outputBufferAllocation, const bool is64Bit) const
{
    const UVec3 gridSize         = getShaderGridSize(m_imageType, m_imageSize);
    const IVec3 extendedGridSize = IVec3(NUM_INVOCATIONS_PER_PIXEL * gridSize.x(), gridSize.y(), gridSize.z());

    tcu::ConstPixelBufferAccess resultBuffer(m_format, gridSize.x(), gridSize.y(), gridSize.z(),
                                             outputBufferAllocation.getHostPtr());

    for (int32_t z = 0; z < resultBuffer.getDepth(); z++)
        for (int32_t y = 0; y < resultBuffer.getHeight(); y++)
            for (int32_t x = 0; x < resultBuffer.getWidth(); x++)
            {
                const void *resultValue = resultBuffer.getPixelPtr(x, y, z);
                int32_t floatToIntValue = 0;
                bool isFloatValue       = false;
                if (isFloatFormat(mapTextureFormat(m_format)))
                {
                    isFloatValue    = true;
                    floatToIntValue = static_cast<int32_t>(*((float *)resultValue));
                }

                if (isOrderIndependentAtomicOperation(m_operation))
                {
                    if (isUintFormat(mapTextureFormat(m_format)))
                    {
                        if (is64Bit)
                        {
                            if (!isValueCorrect<uint64_t>(*((uint64_t *)resultValue), x, y, z, gridSize,
                                                          extendedGridSize))
                                return false;
                        }
                        else
                        {
                            if (!isValueCorrect<uint32_t>(*((uint32_t *)resultValue), x, y, z, gridSize,
                                                          extendedGridSize))
                                return false;
                        }
                    }
                    else if (isIntFormat(mapTextureFormat(m_format)))
                    {
                        if (is64Bit)
                        {
                            if (!isValueCorrect<int64_t>(*((int64_t *)resultValue), x, y, z, gridSize,
                                                         extendedGridSize))
                                return false;
                        }
                        else
                        {
                            if (!isValueCorrect<int32_t>(*((int32_t *)resultValue), x, y, z, gridSize,
                                                         extendedGridSize))
                                return false;
                        }
                    }
                    else
                    {
                        if (m_format.type == tcu::TextureFormat::HALF_FLOAT)
                        {
                            if (tcu::getNumUsedChannels(m_format.order) == 2)
                            {
                                if (!isValueCorrect<F16Vec2>(*((F16Vec2 *)resultValue), x, y, z, gridSize,
                                                             extendedGridSize))
                                    return false;
                            }
                            else
                            {
                                if (!isValueCorrect<F16Vec4>(*((F16Vec4 *)resultValue), x, y, z, gridSize,
                                                             extendedGridSize))
                                    return false;
                            }
                        }
                        else
                        {
                            // 32-bit floating point
                            if (!isValueCorrect<int32_t>(floatToIntValue, x, y, z, gridSize, extendedGridSize))
                                return false;
                        }
                    }
                }
                else if (m_operation == ATOMIC_OPERATION_EXCHANGE)
                {
                    if (m_format.type == tcu::TextureFormat::HALF_FLOAT)
                    {
                        for (int32_t c = 0; c < tcu::getNumUsedChannels(m_format.order); ++c)
                        {
                            // Check if the end result equals one of the atomic args.
                            bool matchFound = false;

                            for (int32_t i = 0; i < static_cast<int32_t>(NUM_INVOCATIONS_PER_PIXEL) && !matchFound; i++)
                            {
                                const IVec3 gid(x + i * gridSize.x(), y, z);

                                F16Vec4 ref =
                                    getAtomicFuncArgument<F16Vec4>(m_format, m_operation, gid, extendedGridSize);

                                matchFound = tcu::getNumUsedChannels(m_format.order) == 2 ?
                                                 (*((F16Vec2 *)resultValue))[c] == ref[c] :
                                                 (*((F16Vec4 *)resultValue))[c] == ref[c];
                            }

                            if (!matchFound)
                                return false;
                        }
                    }
                    else
                    {
                        // Check if the end result equals one of the atomic args.
                        bool matchFound = false;

                        for (int32_t i = 0; i < static_cast<int32_t>(NUM_INVOCATIONS_PER_PIXEL) && !matchFound; i++)
                        {
                            const IVec3 gid(x + i * gridSize.x(), y, z);
                            matchFound =
                                is64Bit ?
                                    (*((int64_t *)resultValue) ==
                                     getAtomicFuncArgument<int64_t>(m_format, m_operation, gid, extendedGridSize)) :
                                isFloatValue ?
                                    floatToIntValue ==
                                        getAtomicFuncArgument<int32_t>(m_format, m_operation, gid, extendedGridSize) :
                                    (*((int32_t *)resultValue) ==
                                     getAtomicFuncArgument<int32_t>(m_format, m_operation, gid, extendedGridSize));
                        }

                        if (!matchFound)
                            return false;
                    }
                }
                else if (m_operation == ATOMIC_OPERATION_COMPARE_EXCHANGE)
                {
                    // Check if the end result equals one of the atomic args.
                    bool matchFound = false;

                    for (int32_t i = 0; i < static_cast<int32_t>(NUM_INVOCATIONS_PER_PIXEL) && !matchFound; i++)
                    {
                        const IVec3 gid(x + i * gridSize.x(), y, z);
                        matchFound =
                            is64Bit ? (*((int64_t *)resultValue) ==
                                       getAtomicFuncArgument<int64_t>(m_format, m_operation, gid, extendedGridSize)) :
                            isFloatValue ?
                                      floatToIntValue ==
                                          getAtomicFuncArgument<int32_t>(m_format, m_operation, gid, extendedGridSize) :
                                      (*((int32_t *)resultValue) ==
                                       getAtomicFuncArgument<int32_t>(m_format, m_operation, gid, extendedGridSize));
                    }

                    if (!matchFound)
                        return false;
                }
                else
                    DE_ASSERT(false);
            }
    return true;
}

template <typename T>
bool BinaryAtomicEndResultInstance::isValueCorrect(const T resultValue, int32_t x, int32_t y, int32_t z,
                                                   const UVec3 &gridSize, const IVec3 extendedGridSize) const
{
    T reference = getOperationInitialValue<T>(m_operation);
    for (int32_t i = 0; i < static_cast<int32_t>(NUM_INVOCATIONS_PER_PIXEL); i++)
    {
        const IVec3 gid(x + i * gridSize.x(), y, z);
        T arg     = getAtomicFuncArgument<T>(m_format, m_operation, gid, extendedGridSize);
        reference = computeBinaryAtomicOperationResult(m_operation, reference, arg);
    }
    return (resultValue == reference);
}

TestInstance *BinaryAtomicEndResultCase::createInstance(Context &context) const
{
    return new BinaryAtomicEndResultInstance(context, m_name, m_imageType, m_imageSize, m_format, m_tiling, m_operation,
                                             m_useTransfer, m_readType, m_backingType);
}

class BinaryAtomicIntermValuesInstance : public BinaryAtomicInstanceBase
{
public:
    BinaryAtomicIntermValuesInstance(Context &context, const string &name, const ImageType imageType,
                                     const tcu::UVec3 &imageSize, const TextureFormat &format,
                                     const VkImageTiling tiling, const AtomicOperation operation,
                                     const bool useTransfer, const ShaderReadType shaderReadType,
                                     const ImageBackingType backingType)
        : BinaryAtomicInstanceBase(context, name, imageType, imageSize, format, tiling, operation, useTransfer,
                                   shaderReadType, backingType)
    {
    }

    virtual uint32_t getOutputBufferSize(void) const;

    virtual void prepareResources(const bool useTransfer);
    virtual void prepareDescriptors(const bool isTexelBuffer);

    virtual void commandsBeforeCompute(const VkCommandBuffer cmdBuffer) const;
    virtual void commandsAfterCompute(const VkCommandBuffer cmdBuffer, const VkPipeline pipeline,
                                      const VkPipelineLayout pipelineLayout, const VkDescriptorSet descriptorSet,
                                      const VkDeviceSize &range, const bool useTransfer);

    virtual bool verifyResult(Allocation &outputBufferAllocation, const bool is64Bit) const;

protected:
    template <typename T>
    bool areValuesCorrect(tcu::ConstPixelBufferAccess &resultBuffer, const bool isFloatingPoint, int32_t x, int32_t y,
                          int32_t z, const UVec3 &gridSize, const IVec3 extendedGridSize) const;

    template <typename T>
    bool areValuesCorrectVector(tcu::ConstPixelBufferAccess &resultBuffer, int32_t x, int32_t y, int32_t z,
                                const UVec3 &gridSize, const IVec3 extendedGridSize) const;

    template <typename T>
    bool verifyRecursive(const int32_t index, const T valueSoFar, bool argsUsed[NUM_INVOCATIONS_PER_PIXEL],
                         const T atomicArgs[NUM_INVOCATIONS_PER_PIXEL],
                         const T resultValues[NUM_INVOCATIONS_PER_PIXEL]) const;
    de::MovePtr<Image> m_intermResultsImage;
    Move<VkImageView> m_intermResultsImageView;
};

uint32_t BinaryAtomicIntermValuesInstance::getOutputBufferSize(void) const
{
    return NUM_INVOCATIONS_PER_PIXEL * tcu::getPixelSize(m_format) * getNumPixels(m_imageType, m_imageSize);
}

void BinaryAtomicIntermValuesInstance::prepareResources(const bool useTransfer)
{
    const UVec3 layerSize       = getLayerSize(m_imageType, m_imageSize);
    const bool isCubeBasedImage = (m_imageType == IMAGE_TYPE_CUBE || m_imageType == IMAGE_TYPE_CUBE_ARRAY);
    const UVec3 extendedLayerSize =
        isCubeBasedImage ?
            UVec3(NUM_INVOCATIONS_PER_PIXEL * layerSize.x(), NUM_INVOCATIONS_PER_PIXEL * layerSize.y(), layerSize.z()) :
            UVec3(NUM_INVOCATIONS_PER_PIXEL * layerSize.x(), layerSize.y(), layerSize.z());

    createImageAndView(mapTextureFormat(m_format), extendedLayerSize, useTransfer, m_intermResultsImage,
                       m_intermResultsImageView);
}

void BinaryAtomicIntermValuesInstance::prepareDescriptors(const bool isTexelBuffer)
{
    const VkDescriptorType descriptorType =
        isTexelBuffer ? VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;

    const VkDevice device                  = m_context.getDevice();
    const DeviceInterface &deviceInterface = m_context.getDeviceInterface();

    m_descriptorSetLayout = DescriptorSetLayoutBuilder()
                                .addSingleBinding(descriptorType, VK_SHADER_STAGE_COMPUTE_BIT)
                                .addSingleBinding(descriptorType, VK_SHADER_STAGE_COMPUTE_BIT)
                                .build(deviceInterface, device);

    m_descriptorPool = DescriptorPoolBuilder()
                           .addType(descriptorType, 2u)
                           .build(deviceInterface, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);

    m_descriptorSet = makeDescriptorSet(deviceInterface, device, *m_descriptorPool, *m_descriptorSetLayout);

    if (isTexelBuffer)
    {
        m_descResultBufferView =
            makeBufferView(deviceInterface, device, *(*m_inputBuffer), mapTextureFormat(m_format), 0, VK_WHOLE_SIZE);
        m_descIntermResultsBufferView =
            makeBufferView(deviceInterface, device, *(*m_outputBuffer), mapTextureFormat(m_format), 0, VK_WHOLE_SIZE);

        DescriptorSetUpdateBuilder()
            .writeSingle(*m_descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u), descriptorType,
                         &(m_descResultBufferView.get()))
            .writeSingle(*m_descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u), descriptorType,
                         &(m_descIntermResultsBufferView.get()))
            .update(deviceInterface, device);
    }
    else
    {
        const VkDescriptorImageInfo descResultImageInfo =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *m_resultImageView, VK_IMAGE_LAYOUT_GENERAL);
        const VkDescriptorImageInfo descIntermResultsImageInfo =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *m_intermResultsImageView, VK_IMAGE_LAYOUT_GENERAL);

        DescriptorSetUpdateBuilder()
            .writeSingle(*m_descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u), descriptorType,
                         &descResultImageInfo)
            .writeSingle(*m_descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u), descriptorType,
                         &descIntermResultsImageInfo)
            .update(deviceInterface, device);
    }
}

void BinaryAtomicIntermValuesInstance::commandsBeforeCompute(const VkCommandBuffer cmdBuffer) const
{
    const DeviceInterface &deviceInterface = m_context.getDeviceInterface();
    const VkImageSubresourceRange subresourceRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, getNumLayers(m_imageType, m_imageSize));

    const VkImageMemoryBarrier imagePreDispatchBarrier =
        makeImageMemoryBarrier(0u, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                               m_intermResultsImage->get(), subresourceRange);

    deviceInterface.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                       VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, false, 0u, nullptr, 0u, nullptr, 1u,
                                       &imagePreDispatchBarrier);
}

void BinaryAtomicIntermValuesInstance::commandsAfterCompute(const VkCommandBuffer cmdBuffer, const VkPipeline pipeline,
                                                            const VkPipelineLayout pipelineLayout,
                                                            const VkDescriptorSet descriptorSet,
                                                            const VkDeviceSize &range, const bool useTransfer)
{
    // nothing is needed for texel image buffer
    if (m_imageType == IMAGE_TYPE_BUFFER)
        return;

    const DeviceInterface &deviceInterface = m_context.getDeviceInterface();
    const VkImageSubresourceRange subresourceRange =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, getNumLayers(m_imageType, m_imageSize));
    const UVec3 layerSize = getLayerSize(m_imageType, m_imageSize);

    if (useTransfer)
    {
        const VkImageMemoryBarrier imagePostDispatchBarrier =
            makeImageMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_intermResultsImage->get(), subresourceRange);

        deviceInterface.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                           VK_PIPELINE_STAGE_TRANSFER_BIT, false, 0u, nullptr, 0u, nullptr, 1u,
                                           &imagePostDispatchBarrier);

        const UVec3 extendedLayerSize = UVec3(NUM_INVOCATIONS_PER_PIXEL * layerSize.x(), layerSize.y(), layerSize.z());
        const VkBufferImageCopy bufferImageCopyParams =
            makeBufferImageCopy(makeExtent3D(extendedLayerSize), getNumLayers(m_imageType, m_imageSize));

        deviceInterface.cmdCopyImageToBuffer(cmdBuffer, m_intermResultsImage->get(),
                                             VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_outputBuffer->get(), 1u,
                                             &bufferImageCopyParams);
    }
    else
    {
        const VkDevice device = m_context.getDevice();
        const VkDescriptorImageInfo descResultImageInfo =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *m_intermResultsImageView, VK_IMAGE_LAYOUT_GENERAL);
        const VkDescriptorBufferInfo descResultBufferInfo = makeDescriptorBufferInfo(m_outputBuffer->get(), 0, range);

        DescriptorSetUpdateBuilder()
            .writeSingle(descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                         VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &descResultImageInfo)
            .writeSingle(descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u),
                         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &descResultBufferInfo)
            .update(deviceInterface, device);

        const VkImageMemoryBarrier resultImagePostDispatchBarrier =
            makeImageMemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                                   VK_IMAGE_LAYOUT_GENERAL, m_intermResultsImage->get(), subresourceRange);

        deviceInterface.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, false, 0u, nullptr, 0u, nullptr, 1u,
                                           &resultImagePostDispatchBarrier);

        deviceInterface.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        deviceInterface.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0u, 1u,
                                              &descriptorSet, 0u, nullptr);

        switch (m_imageType)
        {
        case IMAGE_TYPE_1D_ARRAY:
            deviceInterface.cmdDispatch(cmdBuffer, NUM_INVOCATIONS_PER_PIXEL * layerSize.x(),
                                        subresourceRange.layerCount, layerSize.z());
            break;
        case IMAGE_TYPE_2D_ARRAY:
        case IMAGE_TYPE_CUBE:
        case IMAGE_TYPE_CUBE_ARRAY:
            deviceInterface.cmdDispatch(cmdBuffer, NUM_INVOCATIONS_PER_PIXEL * layerSize.x(), layerSize.y(),
                                        subresourceRange.layerCount);
            break;
        default:
            deviceInterface.cmdDispatch(cmdBuffer, NUM_INVOCATIONS_PER_PIXEL * layerSize.x(), layerSize.y(),
                                        layerSize.z());
            break;
        }
    }
}

bool BinaryAtomicIntermValuesInstance::verifyResult(Allocation &outputBufferAllocation, const bool is64Bit) const
{
    const UVec3 gridSize         = getShaderGridSize(m_imageType, m_imageSize);
    const IVec3 extendedGridSize = IVec3(NUM_INVOCATIONS_PER_PIXEL * gridSize.x(), gridSize.y(), gridSize.z());

    tcu::ConstPixelBufferAccess resultBuffer(m_format, extendedGridSize.x(), extendedGridSize.y(), extendedGridSize.z(),
                                             outputBufferAllocation.getHostPtr());

    for (int32_t z = 0; z < resultBuffer.getDepth(); z++)
        for (int32_t y = 0; y < resultBuffer.getHeight(); y++)
            for (uint32_t x = 0; x < gridSize.x(); x++)
            {
                if (isUintFormat(mapTextureFormat(m_format)))
                {
                    if (is64Bit)
                    {
                        if (!areValuesCorrect<uint64_t>(resultBuffer, false, x, y, z, gridSize, extendedGridSize))
                            return false;
                    }
                    else
                    {
                        if (!areValuesCorrect<uint32_t>(resultBuffer, false, x, y, z, gridSize, extendedGridSize))
                            return false;
                    }
                }
                else if (isIntFormat(mapTextureFormat(m_format)))
                {
                    if (is64Bit)
                    {
                        if (!areValuesCorrect<int64_t>(resultBuffer, false, x, y, z, gridSize, extendedGridSize))
                            return false;
                    }
                    else
                    {
                        if (!areValuesCorrect<int32_t>(resultBuffer, false, x, y, z, gridSize, extendedGridSize))
                            return false;
                    }
                }
                else
                {
                    if (m_format.type == tcu::TextureFormat::HALF_FLOAT)
                    {
                        if (tcu::getNumUsedChannels(m_format.order) == 2)
                        {
                            if (!areValuesCorrectVector<F16Vec2>(resultBuffer, x, y, z, gridSize, extendedGridSize))
                                return false;
                        }
                        else
                        {
                            if (!areValuesCorrectVector<F16Vec4>(resultBuffer, x, y, z, gridSize, extendedGridSize))
                                return false;
                        }
                    }
                    else
                    {
                        // 32-bit floating point
                        if (!areValuesCorrect<int32_t>(resultBuffer, true, x, y, z, gridSize, extendedGridSize))
                            return false;
                    }
                }
            }

    return true;
}

template <typename T>
bool BinaryAtomicIntermValuesInstance::areValuesCorrect(tcu::ConstPixelBufferAccess &resultBuffer,
                                                        const bool isFloatingPoint, int32_t x, int32_t y, int32_t z,
                                                        const UVec3 &gridSize, const IVec3 extendedGridSize) const
{
    T resultValues[NUM_INVOCATIONS_PER_PIXEL];
    T atomicArgs[NUM_INVOCATIONS_PER_PIXEL];
    bool argsUsed[NUM_INVOCATIONS_PER_PIXEL];

    for (int32_t i = 0; i < static_cast<int32_t>(NUM_INVOCATIONS_PER_PIXEL); i++)
    {
        IVec3 gid(x + i * gridSize.x(), y, z);
        T data = *((T *)resultBuffer.getPixelPtr(gid.x(), gid.y(), gid.z()));
        if (isFloatingPoint)
        {
            float fData;
            std::memcpy(&fData, &data, sizeof(fData));
            data = static_cast<T>(fData);
        }
        resultValues[i] = data;
        atomicArgs[i]   = getAtomicFuncArgument<T>(m_format, m_operation, gid, extendedGridSize);
        argsUsed[i]     = false;
    }

    // Verify that the return values form a valid sequence.
    return verifyRecursive(0, getOperationInitialValue<T>(m_operation), argsUsed, atomicArgs, resultValues);
}

template <typename T>
bool BinaryAtomicIntermValuesInstance::areValuesCorrectVector(tcu::ConstPixelBufferAccess &resultBuffer, int32_t x,
                                                              int32_t y, int32_t z, const UVec3 &gridSize,
                                                              const IVec3 extendedGridSize) const
{
    T resultValues[NUM_INVOCATIONS_PER_PIXEL];
    T atomicArgs[NUM_INVOCATIONS_PER_PIXEL];
    bool argsUsed[NUM_INVOCATIONS_PER_PIXEL];

    for (int32_t i = 0; i < static_cast<int32_t>(NUM_INVOCATIONS_PER_PIXEL); i++)
    {
        IVec3 gid(x + i * gridSize.x(), y, z);
        T data          = *((T *)resultBuffer.getPixelPtr(gid.x(), gid.y(), gid.z()));
        resultValues[i] = data;
        atomicArgs[i]   = getAtomicFuncArgument<T>(m_format, m_operation, gid, extendedGridSize);
        argsUsed[i]     = false;
    }

    bool allMatch = true;
    for (int32_t c = 0; c < T::SIZE; ++c)
    {
        // Verify that the return values form a valid sequence.
        Half resultValuesComp[NUM_INVOCATIONS_PER_PIXEL];
        Half atomicArgsComp[NUM_INVOCATIONS_PER_PIXEL];

        for (int32_t i = 0; i < static_cast<int32_t>(NUM_INVOCATIONS_PER_PIXEL); i++)
        {
            resultValuesComp[i] = resultValues[i][c];
            atomicArgsComp[i]   = atomicArgs[i][c];
            argsUsed[i]         = false;
        }

        allMatch = allMatch && verifyRecursive(0, getOperationInitialValue<Half>(m_operation), argsUsed, atomicArgsComp,
                                               resultValuesComp);
    }
    return allMatch;
}

template <typename T>
bool BinaryAtomicIntermValuesInstance::verifyRecursive(const int32_t index, const T valueSoFar,
                                                       bool argsUsed[NUM_INVOCATIONS_PER_PIXEL],
                                                       const T atomicArgs[NUM_INVOCATIONS_PER_PIXEL],
                                                       const T resultValues[NUM_INVOCATIONS_PER_PIXEL]) const
{
    if (index >= static_cast<int32_t>(NUM_INVOCATIONS_PER_PIXEL))
        return true;

    for (int32_t i = 0; i < static_cast<int32_t>(NUM_INVOCATIONS_PER_PIXEL); i++)
    {
        if (!argsUsed[i] && resultValues[i] == valueSoFar)
        {
            argsUsed[i] = true;

            if (verifyRecursive(index + 1, computeBinaryAtomicOperationResult(m_operation, valueSoFar, atomicArgs[i]),
                                argsUsed, atomicArgs, resultValues))
            {
                return true;
            }

            argsUsed[i] = false;
        }
    }

    return false;
}

TestInstance *BinaryAtomicIntermValuesCase::createInstance(Context &context) const
{
    return new BinaryAtomicIntermValuesInstance(context, m_name, m_imageType, m_imageSize, m_format, m_tiling,
                                                m_operation, m_useTransfer, m_readType, m_backingType);
}

class StorageTexelBufferAtomic32BitIndexInstance : public vkt::TestInstance
{
public:
    StorageTexelBufferAtomic32BitIndexInstance(Context &context) : vkt::TestInstance(context)
    {
    }

    virtual tcu::TestStatus iterate(void) override
    {
        const DeviceInterface &vk       = m_context.getDeviceInterface();
        const VkDevice device           = m_context.getDevice();
        const VkQueue queue             = m_context.getUniversalQueue();
        const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
        Allocator &allocator            = m_context.getDefaultAllocator();

        // Allocate Storage Texel Buffer of exactly 131072 elements to ensure index 65536 is in-bounds
        // (131072 is 2 * 65536, providing a comfortable margin beyond the 16-bit boundary)
        const VkDeviceSize bufferElements = 131072u;
        const VkDeviceSize bufferSize     = bufferElements * sizeof(uint32_t);
        const auto bufferCreateInfo       = makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT |
                                                                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        BufferWithMemory testBuffer(vk, device, allocator, bufferCreateInfo, MemoryRequirement::HostVisible);

        // Create Buffer View
        const VkBufferViewCreateInfo viewCreateInfo = {
            VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, // sType
            nullptr,                                   // pNext
            0u,                                        // flags
            testBuffer.get(),                          // buffer
            VK_FORMAT_R32_UINT,                        // format
            0ull,                                      // offset
            bufferSize                                 // range
        };
        const Unique<VkBufferView> testBufferView(createBufferView(vk, device, &viewCreateInfo));

        // Descriptor Set Layout & Descriptor Pool
        DescriptorSetLayoutBuilder layoutBuilder;
        layoutBuilder.addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT);
        const auto descriptorSetLayout = layoutBuilder.build(vk, device);

        DescriptorPoolBuilder poolBuilder;
        poolBuilder.addType(VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1u);
        const auto descriptorPool =
            poolBuilder.build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
        const auto descriptorSet = makeDescriptorSet(vk, device, descriptorPool.get(), descriptorSetLayout.get());

        DescriptorSetUpdateBuilder updateBuilder;
        updateBuilder.writeSingle(descriptorSet.get(), DescriptorSetUpdateBuilder::Location::binding(0u),
                                  VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, &testBufferView.get());
        updateBuilder.update(vk, device);

        const PipelineLayoutWrapper pipelineLayout(PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC, vk, device,
                                                   descriptorSetLayout.get());

        const auto &binaries = m_context.getBinaryCollection();
        const Unique<VkShaderModule> shaderModule(createShaderModule(vk, device, binaries.get("comp"), 0u));
        const Unique<VkPipeline> pipeline(makeComputePipeline(vk, device, pipelineLayout.get(), shaderModule.get()));

        CommandPoolWithBuffer cmd(vk, device, queueFamilyIndex);
        const auto cmdBuffer = *cmd.cmdBuffer;

        beginCommandBuffer(vk, cmdBuffer);

        // Clear all the elements of the buffer with 0u value
        vk.cmdFillBuffer(cmdBuffer, testBuffer.get(), 0ull, VK_WHOLE_SIZE, 0u);

        // Insert Pipeline Memory Barrier from transfer write to compute shader read/write
        const VkBufferMemoryBarrier barrierBefore = makeBufferMemoryBarrier(
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, testBuffer.get(),
            0ull, VK_WHOLE_SIZE);
        vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 0u,
                              nullptr, 1u, &barrierBefore, 0u, nullptr);

        vk.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.get());
        vk.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout.get(), 0u, 1u,
                                 &descriptorSet.get(), 0u, nullptr);
        vk.cmdDispatch(cmdBuffer, 1u, 1u, 1u);

        // Pipeline barrier from compute shader write to host read
        const VkBufferMemoryBarrier barrierAfter = makeBufferMemoryBarrier(
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, testBuffer.get(), 0ull, VK_WHOLE_SIZE);
        vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                              nullptr, 1u, &barrierAfter, 0u, nullptr);

        endCommandBuffer(vk, cmdBuffer);

        submitCommandsAndWait(vk, device, queue, cmdBuffer);

        // Invalidate host-visible buffer allocation and check values
        invalidateAlloc(vk, device, testBuffer.getAllocation());
        const uint32_t *resData =
            reinterpret_cast<const uint32_t *>(static_cast<const uint8_t *>(testBuffer.getAllocation().getHostPtr()) +
                                               testBuffer.getAllocation().getOffset());

        if (resData[0] != 0u)
        {
            return tcu::TestStatus::fail("Atomic operation wrote to index 0 (wrapped from index 65536)!");
        }
        if (resData[65536] != 1u)
        {
            return tcu::TestStatus::fail("Atomic operation did not write successfully to index 65536!");
        }

        return tcu::TestStatus::pass("Pass");
    }
};

class StorageTexelBufferAtomic32BitIndexCase : public vkt::TestCase
{
public:
    StorageTexelBufferAtomic32BitIndexCase(tcu::TestContext &testCtx, const std::string &name)
        : vkt::TestCase(testCtx, name)
    {
    }

    virtual ~StorageTexelBufferAtomic32BitIndexCase(void)
    {
    }

    virtual void initPrograms(SourceCollections &programCollection) const override
    {
        programCollection.glslSources.add("comp")
            << glu::ComputeSource("#version 450\n"
                                  "layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;\n"
                                  "layout(binding = 0, r32ui) uniform uimageBuffer u_buf;\n"
                                  "void main() {\n"
                                  "    imageAtomicAdd(u_buf, 65536, 1u);\n"
                                  "}\n");
    }

    virtual void checkSupport(Context &context) const override
    {
        const InstanceInterface &vki          = context.getInstanceInterface();
        const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();

        const VkPhysicalDeviceProperties deviceProperties = getPhysicalDeviceProperties(vki, physicalDevice);
        if (deviceProperties.limits.maxTexelBufferElements < 131072u)
        {
            TCU_THROW(NotSupportedError, "maxTexelBufferElements is less than 131072");
        }

        const VkFormatProperties properties =
            getPhysicalDeviceFormatProperties(vki, physicalDevice, VK_FORMAT_R32_UINT);

        if ((properties.bufferFeatures & VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT) == 0)
        {
            TCU_THROW(NotSupportedError,
                      "VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT not supported for VK_FORMAT_R32_UINT");
        }

        if ((properties.bufferFeatures & VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_ATOMIC_BIT) == 0)
        {
            TCU_THROW(NotSupportedError,
                      "VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_ATOMIC_BIT not supported for VK_FORMAT_R32_UINT");
        }
    }

    virtual TestInstance *createInstance(Context &context) const override
    {
        return new StorageTexelBufferAtomic32BitIndexInstance(context);
    }
};

} // namespace

tcu::TestCaseGroup *createImageAtomicOperationTests(tcu::TestContext &testCtx)
{
    de::MovePtr<tcu::TestCaseGroup> imageAtomicOperationsTests(new tcu::TestCaseGroup(testCtx, "atomic_operations"));

    struct ImageParams
    {
        ImageParams(const ImageType imageType, const tcu::UVec3 &imageSize)
            : m_imageType(imageType)
            , m_imageSize(imageSize)
        {
        }
        const ImageType m_imageType;
        const tcu::UVec3 m_imageSize;
    };

    const ImageParams imageParamsArray[] = {ImageParams(IMAGE_TYPE_1D, tcu::UVec3(64u, 1u, 1u)),
                                            ImageParams(IMAGE_TYPE_1D_ARRAY, tcu::UVec3(64u, 1u, 8u)),
                                            ImageParams(IMAGE_TYPE_2D, tcu::UVec3(64u, 64u, 1u)),
                                            ImageParams(IMAGE_TYPE_2D_ARRAY, tcu::UVec3(64u, 64u, 8u)),
                                            ImageParams(IMAGE_TYPE_3D, tcu::UVec3(48u, 48u, 8u)),
                                            ImageParams(IMAGE_TYPE_CUBE, tcu::UVec3(64u, 64u, 1u)),
                                            ImageParams(IMAGE_TYPE_CUBE_ARRAY, tcu::UVec3(64u, 64u, 2u)),
                                            ImageParams(IMAGE_TYPE_BUFFER, tcu::UVec3(64u, 1u, 1u))};

    const tcu::TextureFormat formats[] = {
        tcu::TextureFormat(tcu::TextureFormat::R, tcu::TextureFormat::UNSIGNED_INT32),
        tcu::TextureFormat(tcu::TextureFormat::R, tcu::TextureFormat::SIGNED_INT32),
        tcu::TextureFormat(tcu::TextureFormat::R, tcu::TextureFormat::FLOAT),
        tcu::TextureFormat(tcu::TextureFormat::R, tcu::TextureFormat::UNSIGNED_INT64),
        tcu::TextureFormat(tcu::TextureFormat::R, tcu::TextureFormat::SIGNED_INT64),
#ifndef CTS_USES_VULKANSC
        tcu::TextureFormat(tcu::TextureFormat::RG, tcu::TextureFormat::HALF_FLOAT),
        tcu::TextureFormat(tcu::TextureFormat::RGBA, tcu::TextureFormat::HALF_FLOAT),
#endif // CTS_USES_VULKANSC
    };

    static const VkImageTiling s_tilings[] = {
        VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_TILING_LINEAR,
    };

    const struct
    {
        ShaderReadType type;
        const char *name;
    } readTypes[] = {
        {ShaderReadType::NORMAL, "normal_read"},
#ifndef CTS_USES_VULKANSC
        {ShaderReadType::SPARSE, "sparse_read"},
#endif // CTS_USES_VULKANSC
    };

    const struct
    {
        ImageBackingType type;
        const char *name;
    } backingTypes[] = {
        {ImageBackingType::NORMAL, "normal_img"},
#ifndef CTS_USES_VULKANSC
        {ImageBackingType::SPARSE, "sparse_img"},
#endif // CTS_USES_VULKANSC
    };

    for (uint32_t operationI = 0; operationI < ATOMIC_OPERATION_LAST; operationI++)
    {
        const AtomicOperation operation = (AtomicOperation)operationI;

        de::MovePtr<tcu::TestCaseGroup> operationGroup(
            new tcu::TestCaseGroup(testCtx, getAtomicOperationCaseName(operation).c_str()));

        for (uint32_t imageTypeNdx = 0; imageTypeNdx < DE_LENGTH_OF_ARRAY(imageParamsArray); imageTypeNdx++)
        {
            const ImageType imageType  = imageParamsArray[imageTypeNdx].m_imageType;
            const tcu::UVec3 imageSize = imageParamsArray[imageTypeNdx].m_imageSize;

            de::MovePtr<tcu::TestCaseGroup> imageTypeGroup(
                new tcu::TestCaseGroup(testCtx, getImageTypeName(imageType).c_str()));

            for (int useTransferIdx = 0; useTransferIdx < 2; ++useTransferIdx)
            {
                const bool useTransfer = (useTransferIdx > 0);
                const string groupName = (!useTransfer ? "no" : "") + string("transfer");

                de::MovePtr<tcu::TestCaseGroup> transferGroup(new tcu::TestCaseGroup(testCtx, groupName.c_str()));

                for (int readTypeIdx = 0; readTypeIdx < DE_LENGTH_OF_ARRAY(readTypes); ++readTypeIdx)
                {
                    const auto &readType = readTypes[readTypeIdx];

                    de::MovePtr<tcu::TestCaseGroup> readTypeGroup(new tcu::TestCaseGroup(testCtx, readType.name));

                    for (int backingTypeIdx = 0; backingTypeIdx < DE_LENGTH_OF_ARRAY(backingTypes); ++backingTypeIdx)
                    {
                        const auto &backingType = backingTypes[backingTypeIdx];

                        de::MovePtr<tcu::TestCaseGroup> backingTypeGroup(
                            new tcu::TestCaseGroup(testCtx, backingType.name));

                        for (uint32_t formatNdx = 0; formatNdx < DE_LENGTH_OF_ARRAY(formats); formatNdx++)
                        {
                            for (int tilingNdx = 0; tilingNdx < DE_LENGTH_OF_ARRAY(s_tilings); tilingNdx++)
                            {
                                const TextureFormat &format  = formats[formatNdx];
                                const std::string formatName = getShaderImageFormatQualifier(format);
                                const char *suffix = (s_tilings[tilingNdx] == VK_IMAGE_TILING_OPTIMAL) ? "" : "_linear";

                                // Need SPIRV programs in vktImageAtomicSpirvShaders.cpp for linear tiling case
                                if (imageType == IMAGE_TYPE_BUFFER &&
                                    ((format.type != tcu::TextureFormat::FLOAT) &&
                                     (format.type != tcu::TextureFormat::HALF_FLOAT)) &&
                                    (s_tilings[tilingNdx] == VK_IMAGE_TILING_LINEAR))
                                {
                                    continue;
                                }

                                // Only 2D and 3D images may support sparse residency.
                                // VK_IMAGE_TILING_LINEAR does not support sparse residency
                                const auto vkImageType = mapImageType(imageType);
                                if (backingType.type == ImageBackingType::SPARSE &&
                                    ((vkImageType != VK_IMAGE_TYPE_2D && vkImageType != VK_IMAGE_TYPE_3D) ||
                                     (s_tilings[tilingNdx] == VK_IMAGE_TILING_LINEAR)))
                                    continue;

                                // Only some operations are supported on floating-point
                                if (format.type == tcu::TextureFormat::FLOAT ||
                                    format.type == tcu::TextureFormat::HALF_FLOAT)
                                {
                                    if (operation != ATOMIC_OPERATION_ADD &&
#ifndef CTS_USES_VULKANSC
                                        operation != ATOMIC_OPERATION_MIN && operation != ATOMIC_OPERATION_MAX &&
#endif // CTS_USES_VULKANSC
                                        operation != ATOMIC_OPERATION_EXCHANGE)
                                    {
                                        continue;
                                    }
                                }

                                if (readType.type == ShaderReadType::SPARSE)
                                {
                                    // When using transfer, shader reads will not be used, so avoid creating two identical cases.
                                    if (useTransfer)
                                        continue;

                                    // Sparse reads are not supported for all types of images.
                                    if (imageType == IMAGE_TYPE_1D || imageType == IMAGE_TYPE_1D_ARRAY ||
                                        imageType == IMAGE_TYPE_BUFFER)
                                        continue;
                                }

                                //!< Atomic case checks the end result of the operations, and not the intermediate return values
                                const string caseEndResult = formatName + "_end_result" + suffix;
                                backingTypeGroup->addChild(new BinaryAtomicEndResultCase(
                                    testCtx, caseEndResult, imageType, imageSize, format, s_tilings[tilingNdx],
                                    operation, useTransfer, readType.type, backingType.type, glu::GLSL_VERSION_450));

                                //!< Atomic case checks the return values of the atomic function and not the end result.
                                const string caseIntermValues = formatName + "_intermediate_values" + suffix;
                                backingTypeGroup->addChild(new BinaryAtomicIntermValuesCase(
                                    testCtx, caseIntermValues, imageType, imageSize, format, s_tilings[tilingNdx],
                                    operation, useTransfer, readType.type, backingType.type, glu::GLSL_VERSION_450));
                            }
                        }

                        readTypeGroup->addChild(backingTypeGroup.release());
                    }

                    transferGroup->addChild(readTypeGroup.release());
                }

                imageTypeGroup->addChild(transferGroup.release());
            }

            operationGroup->addChild(imageTypeGroup.release());
        }

        imageAtomicOperationsTests->addChild(operationGroup.release());
    }

    de::MovePtr<tcu::TestCaseGroup> indexingGroup(new tcu::TestCaseGroup(testCtx, "indexing"));
    indexingGroup->addChild(
        new StorageTexelBufferAtomic32BitIndexCase(testCtx, "storage_texel_buffer_atomic_32bit_index"));
    imageAtomicOperationsTests->addChild(indexingGroup.release());

    return imageAtomicOperationsTests.release();
}

} // namespace image
} // namespace vkt
