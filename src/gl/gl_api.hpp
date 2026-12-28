#pragma once

// The part of OpenGL that vkPost uses: types, enum values (from Khronos' glcorearb.h) and a table of the functions,
// loaded with the application's glXGetProcAddress or eglGetProcAddress. No GL headers or libraries are needed to build.
//
// The types and enum values are from glcorearb.h: Copyright 2013-2020 The Khronos Group Inc., SPDX-License-Identifier: MIT

#include <cstddef>
#include <cstdint>

namespace vkPost::gl
{
    using GLenum     = unsigned int;
    using GLuint     = unsigned int;
    using GLint      = int;
    using GLsizei    = int;
    using GLboolean  = unsigned char;
    using GLfloat    = float;
    using GLdouble   = double;
    using GLbitfield = unsigned int;
    using GLchar     = char;
    using GLubyte    = unsigned char;
    using GLintptr   = std::ptrdiff_t;
    using GLsizeiptr = std::ptrdiff_t;
    using GLsync     = struct __GLsync*;
    using GLuint64   = uint64_t;
    using GLint64    = int64_t;
    using GLuint64   = uint64_t;

    constexpr GLenum GL_NO_ERROR = 0;
    constexpr GLenum GL_FALSE = 0;
    constexpr GLenum GL_TRUE = 1;
    constexpr GLenum GL_ZERO = 0;
    constexpr GLenum GL_ONE = 1;
    constexpr GLenum GL_NONE = 0;
    constexpr GLenum GL_VERSION = 0x1F02;
    constexpr GLenum GL_VENDOR = 0x1F00;
    constexpr GLenum GL_RENDERER = 0x1F01;
    constexpr GLenum GL_SHADING_LANGUAGE_VERSION = 0x8B8C;
    constexpr GLenum GL_EXTENSIONS = 0x1F03;
    constexpr GLenum GL_NUM_EXTENSIONS = 0x821D;
    constexpr GLenum GL_MAJOR_VERSION = 0x821B;
    constexpr GLenum GL_MINOR_VERSION = 0x821C;
    constexpr GLenum GL_CONTEXT_PROFILE_MASK = 0x9126;
    constexpr GLenum GL_CONTEXT_COMPATIBILITY_PROFILE_BIT = 0x00000002;
    constexpr GLenum GL_CONTEXT_CORE_PROFILE_BIT = 0x00000001;
    constexpr GLenum GL_TEXTURE_2D = 0x0DE1;
    constexpr GLenum GL_TEXTURE_3D = 0x806F;
    constexpr GLenum GL_TEXTURE_1D = 0x0DE0;
    constexpr GLenum GL_COMPUTE_SHADER       = 0x91B9;
    constexpr GLenum GL_READ_ONLY            = 0x88B8;
    constexpr GLenum GL_IMAGE_BINDING_NAME    = 0x8F3A;
    constexpr GLenum GL_IMAGE_BINDING_LEVEL   = 0x8F3B;
    constexpr GLenum GL_IMAGE_BINDING_LAYERED = 0x8F3C;
    constexpr GLenum GL_IMAGE_BINDING_LAYER   = 0x8F3D;
    constexpr GLenum GL_IMAGE_BINDING_ACCESS  = 0x8F3E;
    constexpr GLenum GL_IMAGE_BINDING_FORMAT  = 0x906E;
    constexpr GLenum GL_READ_WRITE           = 0x88BA;
    constexpr GLbitfield GL_ALL_BARRIER_BITS = 0xFFFFFFFF;
    constexpr GLenum GL_TEXTURE_BINDING_1D   = 0x8068;
    constexpr GLenum GL_TEXTURE0 = 0x84C0;
    constexpr GLenum GL_ACTIVE_TEXTURE = 0x84E0;
    constexpr GLenum GL_TEXTURE_BINDING_2D = 0x8069;
    constexpr GLenum GL_TEXTURE_BINDING_3D = 0x806A;
    constexpr GLenum GL_SAMPLER_BINDING = 0x8919;
    constexpr GLenum GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS = 0x8B4D;
    constexpr GLenum GL_TEXTURE_MIN_FILTER = 0x2801;
    constexpr GLenum GL_TEXTURE_MAG_FILTER = 0x2800;
    constexpr GLenum GL_TEXTURE_WRAP_S = 0x2802;
    constexpr GLenum GL_TEXTURE_WRAP_T = 0x2803;
    constexpr GLenum GL_TEXTURE_WRAP_R = 0x8072;
    constexpr GLenum GL_TEXTURE_MIN_LOD = 0x813A;
    constexpr GLenum GL_TEXTURE_MAX_LOD = 0x813B;
    constexpr GLenum GL_TEXTURE_LOD_BIAS = 0x8501;
    constexpr GLenum GL_TEXTURE_BASE_LEVEL = 0x813C;
    constexpr GLenum GL_TEXTURE_MAX_LEVEL = 0x813D;
    constexpr GLenum GL_TEXTURE_BORDER_COLOR = 0x1004;
    constexpr GLenum GL_NEAREST = 0x2600;
    constexpr GLenum GL_LINEAR = 0x2601;
    constexpr GLenum GL_NEAREST_MIPMAP_NEAREST = 0x2700;
    constexpr GLenum GL_LINEAR_MIPMAP_NEAREST = 0x2701;
    constexpr GLenum GL_NEAREST_MIPMAP_LINEAR = 0x2702;
    constexpr GLenum GL_LINEAR_MIPMAP_LINEAR = 0x2703;
    constexpr GLenum GL_REPEAT = 0x2901;
    constexpr GLenum GL_CLAMP_TO_EDGE = 0x812F;
    constexpr GLenum GL_CLAMP_TO_BORDER = 0x812D;
    constexpr GLenum GL_MIRRORED_REPEAT = 0x8370;
    constexpr GLenum GL_RGBA = 0x1908;
    constexpr GLenum GL_RGB = 0x1907;
    constexpr GLenum GL_RED = 0x1903;
    constexpr GLenum GL_RG = 0x8227;
    constexpr GLenum GL_RED_INTEGER = 0x8D94;
    constexpr GLenum GL_RG_INTEGER = 0x8228;
    constexpr GLenum GL_RGBA_INTEGER = 0x8D99;
    constexpr GLenum GL_DEPTH_STENCIL = 0x84F9;
    constexpr GLenum GL_UNSIGNED_BYTE = 0x1401;
    constexpr GLenum GL_UNSIGNED_SHORT = 0x1403;
    constexpr GLenum GL_FLOAT = 0x1406;
    constexpr GLenum GL_HALF_FLOAT = 0x140B;
    constexpr GLenum GL_UNSIGNED_INT = 0x1405;
    constexpr GLenum GL_INT = 0x1404;
    constexpr GLenum GL_UNSIGNED_INT_24_8 = 0x84FA;
    constexpr GLenum GL_UNSIGNED_INT_2_10_10_10_REV = 0x8368;
    constexpr GLenum GL_RGBA8 = 0x8058;
    constexpr GLenum GL_RGB8 = 0x8051;
    constexpr GLenum GL_RGB565 = 0x8D62;
    constexpr GLenum GL_SRGB8_ALPHA8 = 0x8C43;
    constexpr GLenum GL_R8 = 0x8229;
    constexpr GLenum GL_RG8 = 0x822B;
    constexpr GLenum GL_R16 = 0x822A;
    constexpr GLenum GL_RG16 = 0x822C;
    constexpr GLenum GL_RGBA16 = 0x805B;
    constexpr GLenum GL_R16F = 0x822D;
    constexpr GLenum GL_RG16F = 0x822F;
    constexpr GLenum GL_RGBA16F = 0x881A;
    constexpr GLenum GL_R32F = 0x822E;
    constexpr GLenum GL_RG32F = 0x8230;
    constexpr GLenum GL_RGBA32F = 0x8814;
    constexpr GLenum GL_R32UI = 0x8236;
    constexpr GLenum GL_R32I = 0x8235;
    constexpr GLenum GL_RGBA32UI = 0x8D70;
    constexpr GLenum GL_RGBA32I = 0x8D82;
    constexpr GLenum GL_RGB10_A2 = 0x8059;
    constexpr GLenum GL_R11F_G11F_B10F = 0x8C3A;
    constexpr GLenum GL_DEPTH24_STENCIL8 = 0x88F0;
    constexpr GLenum GL_FRAMEBUFFER = 0x8D40;
    constexpr GLenum GL_READ_FRAMEBUFFER = 0x8CA8;
    constexpr GLenum GL_DRAW_FRAMEBUFFER = 0x8CA9;
    constexpr GLenum GL_READ_FRAMEBUFFER_BINDING = 0x8CAA;
    constexpr GLenum GL_DRAW_FRAMEBUFFER_BINDING = 0x8CA6;
    constexpr GLenum GL_RENDERBUFFER = 0x8D41;
    constexpr GLenum GL_RENDERBUFFER_BINDING = 0x8CA7;
    constexpr GLenum GL_COLOR_ATTACHMENT0 = 0x8CE0;
    constexpr GLenum GL_DEPTH_STENCIL_ATTACHMENT = 0x821A;
    constexpr GLenum GL_FRAMEBUFFER_COMPLETE = 0x8CD5;
    constexpr GLenum GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE = 0x8212;
    constexpr GLenum GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING = 0x8210;
    constexpr GLenum GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE = 0x8211;
    constexpr GLenum GL_SRGB = 0x8C40;
    constexpr GLenum GL_BACK_LEFT = 0x0402;
    constexpr GLenum GL_BACK = 0x0405;
    constexpr GLenum GL_FRONT = 0x0404;
    constexpr GLenum GL_FRONT_LEFT = 0x0400;
    constexpr GLenum GL_COLOR = 0x1800;
    constexpr GLenum GL_STENCIL = 0x1802;
    constexpr GLenum GL_DEPTH = 0x1801;
    constexpr GLenum GL_DRAW_BUFFER = 0x0C01;
    constexpr GLenum GL_READ_BUFFER = 0x0C02;
    constexpr GLenum GL_DRAW_BUFFER0 = 0x8825;
    constexpr GLenum GL_COLOR_BUFFER_BIT = 0x00004000;
    constexpr GLenum GL_DEPTH_BUFFER_BIT = 0x00000100;
    constexpr GLenum GL_STENCIL_BUFFER_BIT = 0x00000400;
    constexpr GLenum GL_VERTEX_SHADER = 0x8B31;
    constexpr GLenum GL_FRAGMENT_SHADER = 0x8B30;
    constexpr GLenum GL_COMPILE_STATUS = 0x8B81;
    constexpr GLenum GL_LINK_STATUS = 0x8B82;
    constexpr GLenum GL_PROGRAM_BINARY_RETRIEVABLE_HINT = 0x8257;
    constexpr GLenum GL_PROGRAM_BINARY_LENGTH = 0x8741;
    constexpr GLenum GL_NUM_PROGRAM_BINARY_FORMATS = 0x87FE;
    constexpr GLenum GL_PROGRAM_BINARY_FORMATS = 0x87FF;
    constexpr GLenum GL_INFO_LOG_LENGTH = 0x8B84;
    constexpr GLenum GL_CURRENT_PROGRAM = 0x8B8D;
    constexpr GLenum GL_ARRAY_BUFFER = 0x8892;
    constexpr GLenum GL_ELEMENT_ARRAY_BUFFER = 0x8893;
    constexpr GLenum GL_UNIFORM_BUFFER = 0x8A11;
    constexpr GLenum GL_TIMESTAMP              = 0x8E28;
    // depth capture
    constexpr GLenum GL_DEPTH_ATTACHMENT = 0x8D00;
    constexpr GLenum GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE = 0x8CD0;
    constexpr GLenum GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME = 0x8CD1;
    constexpr GLenum GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL = 0x8CD2;
    constexpr GLenum GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE = 0x8216;
    constexpr GLenum GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE = 0x8217;
    constexpr GLenum GL_RENDERBUFFER_WIDTH = 0x8D42;
    constexpr GLenum GL_RENDERBUFFER_HEIGHT = 0x8D43;
    constexpr GLenum GL_RENDERBUFFER_SAMPLES = 0x8CAB;
    constexpr GLenum GL_TEXTURE_WIDTH = 0x1000;
    constexpr GLenum GL_TEXTURE_HEIGHT = 0x1001;
    constexpr GLenum GL_TEXTURE_SAMPLES = 0x9106;
    constexpr GLenum GL_TEXTURE = 0x1702;
    constexpr GLenum GL_DEPTH_COMPONENT16 = 0x81A5;
    constexpr GLenum GL_DEPTH_COMPONENT24 = 0x81A6;
    constexpr GLenum GL_DEPTH_COMPONENT32 = 0x81A7;
    constexpr GLenum GL_DEPTH_COMPONENT32F = 0x8CAC;
    constexpr GLenum GL_DEPTH32F_STENCIL8 = 0x8CAD;
    constexpr GLenum GL_QUERY_RESULT           = 0x8866;
    constexpr GLenum GL_QUERY_RESULT_AVAILABLE = 0x8867;
    constexpr GLenum GL_PIXEL_PACK_BUFFER = 0x88EB;
    constexpr GLenum GL_PIXEL_UNPACK_BUFFER = 0x88EC;
    constexpr GLenum GL_COPY_READ_BUFFER = 0x8F36;
    constexpr GLenum GL_COPY_WRITE_BUFFER = 0x8F37;
    constexpr GLenum GL_DRAW_INDIRECT_BUFFER = 0x8F3F;
    constexpr GLenum GL_ARRAY_BUFFER_BINDING = 0x8894;
    constexpr GLenum GL_ELEMENT_ARRAY_BUFFER_BINDING = 0x8895;
    constexpr GLenum GL_UNIFORM_BUFFER_BINDING = 0x8A28;
    constexpr GLenum GL_UNIFORM_BUFFER_START = 0x8A29;
    constexpr GLenum GL_UNIFORM_BUFFER_SIZE = 0x8A2A;
    constexpr GLenum GL_PIXEL_PACK_BUFFER_BINDING = 0x88ED;
    constexpr GLenum GL_PIXEL_UNPACK_BUFFER_BINDING = 0x88EF;
    constexpr GLenum GL_COPY_READ_BUFFER_BINDING = 0x8F36;
    constexpr GLenum GL_COPY_WRITE_BUFFER_BINDING = 0x8F37;
    constexpr GLenum GL_VERTEX_ARRAY_BINDING = 0x85B5;
    constexpr GLenum GL_STREAM_DRAW = 0x88E0;
    constexpr GLenum GL_DYNAMIC_DRAW = 0x88E8;
    constexpr GLenum GL_STATIC_DRAW = 0x88E4;
    constexpr GLenum GL_UNPACK_ALIGNMENT = 0x0CF5;
    constexpr GLenum GL_UNPACK_ROW_LENGTH = 0x0CF2;
    constexpr GLenum GL_UNPACK_SKIP_ROWS = 0x0CF3;
    constexpr GLenum GL_UNPACK_SKIP_PIXELS = 0x0CF4;
    constexpr GLenum GL_UNPACK_IMAGE_HEIGHT = 0x806E;
    constexpr GLenum GL_UNPACK_SKIP_IMAGES = 0x806D;
    constexpr GLenum GL_UNPACK_SWAP_BYTES = 0x0CF0;
    constexpr GLenum GL_UNPACK_LSB_FIRST = 0x0CF1;
    constexpr GLenum GL_PACK_ALIGNMENT = 0x0D05;
    constexpr GLenum GL_PACK_ROW_LENGTH = 0x0D02;
    constexpr GLenum GL_PACK_SKIP_ROWS = 0x0D03;
    constexpr GLenum GL_PACK_SKIP_PIXELS = 0x0D04;
    constexpr GLenum GL_PACK_SWAP_BYTES = 0x0D00;
    constexpr GLenum GL_PACK_LSB_FIRST = 0x0D01;
    constexpr GLenum GL_PACK_IMAGE_HEIGHT = 0x806C;
    constexpr GLenum GL_PACK_SKIP_IMAGES = 0x806B;
    constexpr GLenum GL_VIEWPORT = 0x0BA2;
    constexpr GLenum GL_SCISSOR_BOX = 0x0C10;
    constexpr GLenum GL_SCISSOR_TEST = 0x0C11;
    constexpr GLenum GL_DEPTH_RANGE = 0x0B70;
    constexpr GLenum GL_BLEND = 0x0BE2;
    constexpr GLenum GL_BLEND_SRC_RGB = 0x80C9;
    constexpr GLenum GL_BLEND_DST_RGB = 0x80C8;
    constexpr GLenum GL_BLEND_SRC_ALPHA = 0x80CB;
    constexpr GLenum GL_BLEND_DST_ALPHA = 0x80CA;
    constexpr GLenum GL_BLEND_EQUATION_RGB = 0x8009;
    constexpr GLenum GL_BLEND_EQUATION_ALPHA = 0x883D;
    constexpr GLenum GL_BLEND_COLOR = 0x8005;
    constexpr GLenum GL_COLOR_WRITEMASK = 0x0C23;
    constexpr GLenum GL_COLOR_LOGIC_OP = 0x0BF2;
    constexpr GLenum GL_LOGIC_OP_MODE = 0x0BF0;
    constexpr GLenum GL_COPY = 0x1503;
    constexpr GLenum GL_DITHER = 0x0BD0;
    constexpr GLenum GL_FUNC_ADD = 0x8006;
    constexpr GLenum GL_FUNC_SUBTRACT = 0x800A;
    constexpr GLenum GL_FUNC_REVERSE_SUBTRACT = 0x800B;
    constexpr GLenum GL_MIN = 0x8007;
    constexpr GLenum GL_MAX = 0x8008;
    constexpr GLenum GL_SRC_COLOR = 0x0300;
    constexpr GLenum GL_ONE_MINUS_SRC_COLOR = 0x0301;
    constexpr GLenum GL_DST_COLOR = 0x0306;
    constexpr GLenum GL_ONE_MINUS_DST_COLOR = 0x0307;
    constexpr GLenum GL_SRC_ALPHA = 0x0302;
    constexpr GLenum GL_ONE_MINUS_SRC_ALPHA = 0x0303;
    constexpr GLenum GL_DST_ALPHA = 0x0304;
    constexpr GLenum GL_ONE_MINUS_DST_ALPHA = 0x0305;
    constexpr GLenum GL_CULL_FACE = 0x0B44;
    constexpr GLenum GL_CULL_FACE_MODE = 0x0B45;
    constexpr GLenum GL_FRONT_FACE = 0x0B46;
    constexpr GLenum GL_CCW = 0x0901;
    constexpr GLenum GL_POLYGON_MODE = 0x0B40;
    constexpr GLenum GL_FILL = 0x1B02;
    constexpr GLenum GL_FRONT_AND_BACK = 0x0408;
    constexpr GLenum GL_DEPTH_TEST = 0x0B71;
    constexpr GLenum GL_DEPTH_WRITEMASK = 0x0B72;
    constexpr GLenum GL_DEPTH_FUNC = 0x0B74;
    constexpr GLenum GL_DEPTH_CLAMP = 0x864F;
    constexpr GLenum GL_STENCIL_TEST = 0x0B90;
    constexpr GLenum GL_POLYGON_OFFSET_FILL = 0x8037;
    constexpr GLenum GL_RASTERIZER_DISCARD = 0x8C89;
    constexpr GLenum GL_PRIMITIVE_RESTART = 0x8F9D;
    constexpr GLenum GL_PRIMITIVE_RESTART_FIXED_INDEX = 0x8D69;
    constexpr GLenum GL_MULTISAMPLE = 0x809D;
    constexpr GLenum GL_SAMPLE_ALPHA_TO_COVERAGE = 0x809E;
    constexpr GLenum GL_SAMPLE_ALPHA_TO_ONE = 0x809F;
    constexpr GLenum GL_SAMPLE_COVERAGE = 0x80A0;
    constexpr GLenum GL_SAMPLE_MASK = 0x8E51;
    constexpr GLenum GL_SAMPLE_SHADING = 0x8C36;
    constexpr GLenum GL_FRAMEBUFFER_SRGB = 0x8DB9;
    constexpr GLenum GL_CLIP_DISTANCE0 = 0x3000;
    constexpr GLenum GL_PROGRAM_POINT_SIZE = 0x8642;
    constexpr GLenum GL_STENCIL_FUNC = 0x0B92;
    constexpr GLenum GL_STENCIL_VALUE_MASK = 0x0B93;
    constexpr GLenum GL_STENCIL_REF = 0x0B97;
    constexpr GLenum GL_STENCIL_FAIL = 0x0B94;
    constexpr GLenum GL_STENCIL_PASS_DEPTH_FAIL = 0x0B95;
    constexpr GLenum GL_STENCIL_PASS_DEPTH_PASS = 0x0B96;
    constexpr GLenum GL_STENCIL_WRITEMASK = 0x0B98;
    constexpr GLenum GL_STENCIL_BACK_FUNC = 0x8800;
    constexpr GLenum GL_STENCIL_BACK_VALUE_MASK = 0x8CA4;
    constexpr GLenum GL_STENCIL_BACK_REF = 0x8CA3;
    constexpr GLenum GL_STENCIL_BACK_FAIL = 0x8801;
    constexpr GLenum GL_STENCIL_BACK_PASS_DEPTH_FAIL = 0x8802;
    constexpr GLenum GL_STENCIL_BACK_PASS_DEPTH_PASS = 0x8803;
    constexpr GLenum GL_STENCIL_BACK_WRITEMASK = 0x8CA5;
    constexpr GLenum GL_NEVER = 0x0200;
    constexpr GLenum GL_LESS = 0x0201;
    constexpr GLenum GL_EQUAL = 0x0202;
    constexpr GLenum GL_LEQUAL = 0x0203;
    constexpr GLenum GL_GREATER = 0x0204;
    constexpr GLenum GL_NOTEQUAL = 0x0205;
    constexpr GLenum GL_GEQUAL = 0x0206;
    constexpr GLenum GL_ALWAYS = 0x0207;
    constexpr GLenum GL_KEEP = 0x1E00;
    constexpr GLenum GL_REPLACE = 0x1E01;
    constexpr GLenum GL_INCR = 0x1E02;
    constexpr GLenum GL_DECR = 0x1E03;
    constexpr GLenum GL_INVERT = 0x150A;
    constexpr GLenum GL_INCR_WRAP = 0x8507;
    constexpr GLenum GL_DECR_WRAP = 0x8508;
    constexpr GLenum GL_POINTS = 0x0000;
    constexpr GLenum GL_LINES = 0x0001;
    constexpr GLenum GL_LINE_STRIP = 0x0003;
    constexpr GLenum GL_TRIANGLES = 0x0004;
    constexpr GLenum GL_TRIANGLE_STRIP = 0x0005;
    constexpr GLenum GL_CLIP_ORIGIN = 0x935C;
    constexpr GLenum GL_CLIP_DEPTH_MODE = 0x935D;
    constexpr GLenum GL_LOWER_LEFT = 0x8CA1;
    constexpr GLenum GL_NEGATIVE_ONE_TO_ONE = 0x935E;
    constexpr GLenum GL_TRANSFORM_FEEDBACK_BINDING = 0x8E25;
    constexpr GLenum GL_SHADER_STORAGE_BUFFER = 0x90D2;
    constexpr GLenum GL_QUERY_BUFFER = 0x9192;
    constexpr GLenum GL_TEXTURE_SWIZZLE_R = 0x8E42;
    constexpr GLenum GL_TEXTURE_SWIZZLE_G = 0x8E43;
    constexpr GLenum GL_TEXTURE_SWIZZLE_B = 0x8E44;
    constexpr GLenum GL_TEXTURE_SWIZZLE_A = 0x8E45;
    constexpr GLenum GL_TEXTURE_IMMUTABLE_FORMAT = 0x912F;
    constexpr GLenum GL_MAX_DRAW_BUFFERS = 0x8824;
    constexpr GLenum GL_MAX_TEXTURE_SIZE = 0x0D33;
    constexpr GLenum GL_DONT_CARE = 0x1100;
    constexpr GLenum GL_RENDERBUFFER_RED_SIZE = 0x8D50;
    constexpr GLenum GL_ALPHA_TEST = 0x0BC0;
    constexpr GLenum GL_TEXTURE_FILTER_CONTROL = 0x8500;
    constexpr GLenum GL_TEXTURE_SRGB_DECODE_EXT = 0x8A48;
    constexpr GLenum GL_DECODE_EXT = 0x8A49;
    constexpr GLenum GL_SKIP_DECODE_EXT = 0x8A4A;
    constexpr GLenum GL_SYNC_GPU_COMMANDS_COMPLETE = 0x9117;
    constexpr GLenum GL_SYNC_FLUSH_COMMANDS_BIT = 0x00000001;
    constexpr GLuint64 GL_TIMEOUT_IGNORED = 0xFFFFFFFFFFFFFFFFull;
    constexpr GLenum GL_ALREADY_SIGNALED = 0x911A;
    constexpr GLenum GL_CONDITION_SATISFIED = 0x911C;
    constexpr GLenum GL_FRAMEBUFFER_DEFAULT = 0x8218;
    constexpr GLenum GL_FRAMEBUFFER_UNDEFINED = 0x8219;

    constexpr GLenum GL_SAMPLE_BUFFERS = 0x80A8;
    constexpr GLenum GL_SAMPLES = 0x80A9;
    constexpr GLenum GL_SAMPLE_MASK_VALUE = 0x8E52;
    constexpr GLenum GL_LINE = 0x1B01;
    constexpr GLenum GL_BACK_RIGHT = 0x0403;
    constexpr GLenum GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE = 0x8215;

    constexpr GLenum GL_DOUBLEBUFFER = 0x0C32;

    // X(return type, name, parameters) for every function of the table
#define VKPOST_GL_FUNCTIONS(X) \
    X(GLenum, GetError, ()) \
    X(void, GetProgramBinary, (GLuint program, GLsizei bufSize, GLsizei* length, GLenum* binaryFormat, void* binary)) \
    X(void, ProgramBinary, (GLuint program, GLenum binaryFormat, const void* binary, GLsizei length)) \
    X(void, ProgramParameteri, (GLuint program, GLenum pname, GLint value)) \
    X(void, GetIntegerv, (GLenum pname, GLint* data)) \
    X(void, GetIntegeri_v, (GLenum target, GLuint index, GLint* data)) \
    X(void, GetInteger64i_v, (GLenum target, GLuint index, GLint64* data)) \
    X(void, GetFloatv, (GLenum pname, GLfloat* data)) \
    X(void, GetBooleanv, (GLenum pname, GLboolean* data)) \
    X(void, GetBooleani_v, (GLenum target, GLuint index, GLboolean* data)) \
    X(void, GetDoublev, (GLenum pname, GLdouble* data)) \
    X(const GLubyte*, GetString, (GLenum name)) \
    X(const GLubyte*, GetStringi, (GLenum name, GLuint index)) \
    X(GLboolean, IsEnabled, (GLenum cap)) \
    X(GLboolean, IsEnabledi, (GLenum target, GLuint index)) \
    X(void, Enable, (GLenum cap)) \
    X(void, Disable, (GLenum cap)) \
    X(void, Enablei, (GLenum target, GLuint index)) \
    X(void, Disablei, (GLenum target, GLuint index)) \
    X(void, ActiveTexture, (GLenum texture)) \
    X(void, BindTexture, (GLenum target, GLuint texture)) \
    X(void, GenTextures, (GLsizei n, GLuint* textures)) \
    X(void, DeleteTextures, (GLsizei n, const GLuint* textures)) \
    X(void, TexStorage1D, (GLenum target, GLsizei levels, GLenum internalformat, GLsizei width)) \
    X(void, TexStorage2D, (GLenum target, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height)) \
    X(void, TexStorage3D, (GLenum target, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height, GLsizei depth)) \
    X(void, TexSubImage2D, (GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const void* pixels)) \
    X(void, TexSubImage3D, (GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type, const void* pixels)) \
    X(void, TexParameteri, (GLenum target, GLenum pname, GLint param)) \
    X(void, TextureView, (GLuint texture, GLenum target, GLuint origtexture, GLenum internalformat, GLuint minlevel, GLuint numlevels, GLuint minlayer, GLuint numlayers)) \
    X(void, GenerateMipmap, (GLenum target)) \
    X(void, PixelStorei, (GLenum pname, GLint param)) \
    X(void, ReadPixels, (GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void* pixels)) \
    X(void, ReadBuffer, (GLenum src)) \
    X(void, DrawBuffer, (GLenum buf)) \
    X(void, DrawBuffers, (GLsizei n, const GLenum* bufs)) \
    X(void, GenSamplers, (GLsizei count, GLuint* samplers)) \
    X(void, DeleteSamplers, (GLsizei count, const GLuint* samplers)) \
    X(void, BindSampler, (GLuint unit, GLuint sampler)) \
    X(void, SamplerParameteri, (GLuint sampler, GLenum pname, GLint param)) \
    X(void, SamplerParameterf, (GLuint sampler, GLenum pname, GLfloat param)) \
    X(void, GenFramebuffers, (GLsizei n, GLuint* framebuffers)) \
    X(void, DeleteFramebuffers, (GLsizei n, const GLuint* framebuffers)) \
    X(void, BindFramebuffer, (GLenum target, GLuint framebuffer)) \
    X(void, FramebufferTexture2D, (GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level)) \
    X(void, FramebufferRenderbuffer, (GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer)) \
    X(GLenum, CheckFramebufferStatus, (GLenum target)) \
    X(GLboolean, IsFramebuffer, (GLuint framebuffer)) \
    X(void, BlitFramebuffer, (GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter)) \
    X(void, GetFramebufferAttachmentParameteriv, (GLenum target, GLenum attachment, GLenum pname, GLint* params)) \
    X(void, GetRenderbufferParameteriv, (GLenum target, GLenum pname, GLint* params)) \
    X(void, GenRenderbuffers, (GLsizei n, GLuint* renderbuffers)) \
    X(void, DeleteRenderbuffers, (GLsizei n, const GLuint* renderbuffers)) \
    X(void, BindRenderbuffer, (GLenum target, GLuint renderbuffer)) \
    X(void, RenderbufferStorage, (GLenum target, GLenum internalformat, GLsizei width, GLsizei height)) \
    X(GLuint, CreateShader, (GLenum type)) \
    X(void, ShaderSource, (GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length)) \
    X(void, CompileShader, (GLuint shader)) \
    X(void, GetShaderiv, (GLuint shader, GLenum pname, GLint* params)) \
    X(void, GetShaderInfoLog, (GLuint shader, GLsizei bufSize, GLsizei* length, GLchar* infoLog)) \
    X(void, DeleteShader, (GLuint shader)) \
    X(GLuint, CreateProgram, ()) \
    X(void, AttachShader, (GLuint program, GLuint shader)) \
    X(void, DetachShader, (GLuint program, GLuint shader)) \
    X(void, LinkProgram, (GLuint program)) \
    X(void, GetProgramiv, (GLuint program, GLenum pname, GLint* params)) \
    X(void, GetProgramInfoLog, (GLuint program, GLsizei bufSize, GLsizei* length, GLchar* infoLog)) \
    X(void, DeleteProgram, (GLuint program)) \
    X(void, UseProgram, (GLuint program)) \
    X(void, GenVertexArrays, (GLsizei n, GLuint* arrays)) \
    X(void, DeleteVertexArrays, (GLsizei n, const GLuint* arrays)) \
    X(void, BindVertexArray, (GLuint array)) \
    X(void, GenBuffers, (GLsizei n, GLuint* buffers)) \
    X(void, GenQueries, (GLsizei n, GLuint* ids)) \
    X(void, DeleteQueries, (GLsizei n, const GLuint* ids)) \
    X(void, QueryCounter, (GLuint id, GLenum target)) \
    X(void, GetQueryObjectuiv, (GLuint id, GLenum pname, GLuint* params)) \
    X(void, GetQueryObjectui64v, (GLuint id, GLenum pname, GLuint64* params)) \
    X(void, DeleteBuffers, (GLsizei n, const GLuint* buffers)) \
    X(void, BindBuffer, (GLenum target, GLuint buffer)) \
    X(void, BufferData, (GLenum target, GLsizeiptr size, const void* data, GLenum usage)) \
    X(void, BufferSubData, (GLenum target, GLintptr offset, GLsizeiptr size, const void* data)) \
    X(void, BindBufferBase, (GLenum target, GLuint index, GLuint buffer)) \
    X(void, BindBufferRange, (GLenum target, GLuint index, GLuint buffer, GLintptr offset, GLsizeiptr size)) \
    X(void, DispatchCompute, (GLuint x, GLuint y, GLuint z)) \
    X(void, BindImageTexture, (GLuint unit, GLuint texture, GLint level, GLboolean layered, GLint layer, GLenum access, GLenum format)) \
    X(void, MemoryBarrier, (GLbitfield barriers)) \
    X(void, DrawArrays, (GLenum mode, GLint first, GLsizei count)) \
    X(void, Viewport, (GLint x, GLint y, GLsizei width, GLsizei height)) \
    X(void, Scissor, (GLint x, GLint y, GLsizei width, GLsizei height)) \
    X(void, ColorMask, (GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha)) \
    X(void, ColorMaski, (GLuint index, GLboolean r, GLboolean g, GLboolean b, GLboolean a)) \
    X(void, BlendFuncSeparatei, (GLuint buf, GLenum srcRGB, GLenum dstRGB, GLenum srcAlpha, GLenum dstAlpha)) \
    X(void, BlendEquationSeparatei, (GLuint buf, GLenum modeRGB, GLenum modeAlpha)) \
    X(void, BlendFuncSeparate, (GLenum sfactorRGB, GLenum dfactorRGB, GLenum sfactorAlpha, GLenum dfactorAlpha)) \
    X(void, BlendEquationSeparate, (GLenum modeRGB, GLenum modeAlpha)) \
    X(void, BlendColor, (GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha)) \
    X(void, StencilFuncSeparate, (GLenum face, GLenum func, GLint ref, GLuint mask)) \
    X(void, StencilOpSeparate, (GLenum face, GLenum sfail, GLenum dpfail, GLenum dppass)) \
    X(void, StencilMaskSeparate, (GLenum face, GLuint mask)) \
    X(void, DepthMask, (GLboolean flag)) \
    X(void, DepthFunc, (GLenum func)) \
    X(void, DepthRange, (GLdouble n, GLdouble f)) \
    X(void, CullFace, (GLenum mode)) \
    X(void, FrontFace, (GLenum mode)) \
    X(void, PolygonMode, (GLenum face, GLenum mode)) \
    X(void, LogicOp, (GLenum opcode)) \
    X(void, SampleMaski, (GLuint maskNumber, GLbitfield mask)) \
    X(void, ClearBufferfv, (GLenum buffer, GLint drawbuffer, const GLfloat* value)) \
    X(void, ClearBufferiv, (GLenum buffer, GLint drawbuffer, const GLint* value)) \
    X(void, ClearBufferuiv, (GLenum buffer, GLint drawbuffer, const GLuint* value)) \
    X(void, ClearBufferfi, (GLenum buffer, GLint drawbuffer, GLfloat depth, GLint stencil)) \
    X(void, CopyImageSubData, (GLuint srcName, GLenum srcTarget, GLint srcLevel, GLint srcX, GLint srcY, GLint srcZ, GLuint dstName, GLenum dstTarget, GLint dstLevel, GLint dstX, GLint dstY, GLint dstZ, GLsizei srcWidth, GLsizei srcHeight, GLsizei srcDepth)) \
    X(void, Flush, ()) \
    X(GLsync, FenceSync, (GLenum condition, GLbitfield flags)) \
    X(GLenum, ClientWaitSync, (GLsync sync, GLbitfield flags, GLuint64 timeout)) \
    X(void, DeleteSync, (GLsync sync))

    struct Functions
    {
#define VKPOST_GL_MEMBER(ret, name, params) ret(*name) params = nullptr;
        VKPOST_GL_FUNCTIONS(VKPOST_GL_MEMBER)
#undef VKPOST_GL_MEMBER

        // optional (OpenGL 4.5 or GL_ARB_clip_control)
        void (*ClipControl)(GLenum origin, GLenum depth) = nullptr;
        // optional (OpenGL 4.5 or GL_ARB_direct_state_access): the size of a texture of any kind, without binding it
        void (*GetTextureLevelParameteriv)(GLuint texture, GLint level, GLenum pname, GLint* params) = nullptr;

        using GetProcAddress = void* (*) (const char* name);

        // loads all functions, false (with the missing one in missing) if one isn't there
        // es: an OpenGL ES context, where some functions are optional (see optionalOnEs)
        bool load(GetProcAddress getProcAddress, const char** missing, bool es = false);
    };
    // glDrawBuffer, or the same with glDrawBuffers where it doesn't exist (OpenGL ES)
    void drawBuffer(const Functions& gl, GLenum buffer);
} // namespace vkPost::gl
