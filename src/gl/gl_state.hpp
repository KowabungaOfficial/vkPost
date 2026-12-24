#pragma once

#include "gl_api.hpp"

namespace vkPost::gl
{
    // The game's OpenGL state that vkPost changes while it renders its effects in the game's context, captured before
    // and restored after, like ReShade's OpenGL state block. setDefaults() leaves the state vkPost renders with:
    // no blending, tests, culling, logic op, sRGB writes or scissoring, all colors written, filled polygons.
    class StateBlock
    {
    public:
        // textureUnits: how many texture units vkPost may use (their 2D and 3D textures and samplers are restored)
        // imageUnits: how many image units vkPost may bind (compute shaders of ReShade effects)
        void capture(const Functions& gl, bool compatibility, int textureUnits, int imageUnits = 0);
        // OpenGL ES (3.2): without the desktop-only state; srgbControl: GL_EXT_sRGB_write_control
        void setEs(bool isEs, bool hasSrgbControl)
        {
            es          = isEs;
            srgbControl = hasSrgbControl;
        }
        void setDefaults(const Functions& gl) const;
        void restore(const Functions& gl) const;

    private:
        static constexpr int maxUnits       = 32;
        static constexpr int maxDrawBuffers = 8;

        bool compatibility = false;
        bool es            = false;
        bool srgbControl   = false;
        GLboolean srgbWrites = GL_TRUE; // OpenGL ES with srgbControl
        int  units         = 0;

        GLint activeTexture        = 0;
        GLint textures2d[maxUnits] = {};
        GLint textures3d[maxUnits] = {};
        GLint textures1d[maxUnits] = {};
        static constexpr int maxImageUnits = 8;
        int                  images        = 0;
        struct ImageUnit
        {
            GLint name = 0, level = 0, layered = 0, layer = 0, access = 0, format = 0;
        } imageUnits[maxImageUnits] = {};
        GLint samplers[maxUnits]   = {};

        GLint   program             = 0;
        GLint   vertexArray         = 0;
        GLint   uniformBuffer       = 0;
        GLint   uniformBuffer0      = 0;
        GLint64 uniformBuffer0Start = 0;
        GLint64 uniformBuffer0Size  = 0;
        GLint   uniformBuffer8      = 0; // binding 8: the built-in effects' set 1 (film grain)
        GLint64 uniformBuffer8Start = 0;
        GLint64 uniformBuffer8Size  = 0;
        GLint   pixelPackBuffer     = 0;
        GLint   pixelUnpackBuffer   = 0;
        GLint   renderbuffer        = 0;

        GLint readFramebuffer   = 0;
        GLint drawFramebuffer   = 0;
        GLint defaultDrawBuffer = GL_BACK; // of framebuffer 0
        GLint defaultReadBuffer = GL_BACK;

        GLint viewport[4]   = {};
        GLint scissorBox[4] = {};

        // pixel storage (unpack for uploads, pack for screenshots)
        static constexpr int pixelStoreCount             = 16;
        GLint                pixelStore[pixelStoreCount] = {};

        // capabilities that are switched off
        static constexpr int capabilityCount              = 25;
        GLboolean            enabled[capabilityCount]     = {};
        GLboolean            blendEnabled[maxDrawBuffers] = {};
        GLboolean            clipDistance[8]              = {};

        GLint     blendSrcRgb[maxDrawBuffers]   = {};
        GLint     blendDstRgb[maxDrawBuffers]   = {};
        GLint     blendSrcAlpha[maxDrawBuffers] = {};
        GLint     blendDstAlpha[maxDrawBuffers] = {};
        GLint     blendEqRgb[maxDrawBuffers]    = {};
        GLint     blendEqAlpha[maxDrawBuffers]  = {};
        GLboolean colorMask[maxDrawBuffers][4]  = {};

        GLint     polygonMode[2]        = {};
        GLint     stencilBackWriteMask  = 0;
        GLint     stencilFrontWriteMask = 0;
        GLint     stencilFrontFunc = 0, stencilFrontRef = 0, stencilFrontValueMask = 0;
        GLint     stencilBackFunc = 0, stencilBackRef = 0, stencilBackValueMask = 0;
        GLint     stencilFrontFail = 0, stencilFrontDepthFail = 0, stencilFrontPass = 0;
        GLint     stencilBackFail = 0, stencilBackDepthFail = 0, stencilBackPass = 0;
        GLboolean depthMask     = GL_TRUE;
        GLint     sampleMask    = 0;
        GLint     clipOrigin    = GL_LOWER_LEFT;
        GLint     clipDepthMode = GL_NEGATIVE_ONE_TO_ONE;
    };
} // namespace vkPost::gl
