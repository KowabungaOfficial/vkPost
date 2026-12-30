#include "gl_state.hpp"

#include <algorithm>

namespace vkPost::gl
{
    namespace
    {
        // switched off while vkPost renders; the last one only exists in compatibility profiles
        constexpr GLenum capabilities[] = {
            GL_SCISSOR_TEST,
            GL_DEPTH_TEST,
            GL_STENCIL_TEST,
            GL_CULL_FACE,
            GL_FRAMEBUFFER_SRGB,
            GL_COLOR_LOGIC_OP,
            GL_RASTERIZER_DISCARD,
            GL_SAMPLE_ALPHA_TO_COVERAGE,
            GL_SAMPLE_ALPHA_TO_ONE,
            GL_SAMPLE_COVERAGE,
            GL_SAMPLE_MASK,
            GL_SAMPLE_SHADING,
            GL_POLYGON_OFFSET_FILL,
            GL_PRIMITIVE_RESTART,
            GL_PRIMITIVE_RESTART_FIXED_INDEX,
            GL_DEPTH_CLAMP,
            GL_DITHER,
            GL_ALPHA_TEST,
        };
        constexpr int capabilityTotal = sizeof(capabilities) / sizeof(capabilities[0]);

        // not in OpenGL ES 3.2 (asking for them is an error there); GL_FRAMEBUFFER_SRGB is handled on its own in ES
        bool desktopOnly(GLenum capability)
        {
            switch (capability)
            {
                case GL_FRAMEBUFFER_SRGB:
                case GL_COLOR_LOGIC_OP:
                case GL_SAMPLE_ALPHA_TO_ONE:
                case GL_PRIMITIVE_RESTART:
                case GL_DEPTH_CLAMP:
                case GL_ALPHA_TEST: return true;
                default: return false;
            }
        }

        // pixel storage that OpenGL ES 3.2 has
        bool inEs(GLenum pixelStore)
        {
            switch (pixelStore)
            {
                case GL_UNPACK_SWAP_BYTES:
                case GL_UNPACK_LSB_FIRST:
                case GL_PACK_SWAP_BYTES:
                case GL_PACK_LSB_FIRST:
                case GL_PACK_IMAGE_HEIGHT:
                case GL_PACK_SKIP_IMAGES: return false;
                default: return true;
            }
        }

        constexpr GLenum pixelStores[] = {
            GL_UNPACK_ALIGNMENT,
            GL_UNPACK_ROW_LENGTH,
            GL_UNPACK_SKIP_ROWS,
            GL_UNPACK_SKIP_PIXELS,
            GL_UNPACK_IMAGE_HEIGHT,
            GL_UNPACK_SKIP_IMAGES,
            GL_UNPACK_SWAP_BYTES,
            GL_UNPACK_LSB_FIRST,
            GL_PACK_ALIGNMENT,
            GL_PACK_ROW_LENGTH,
            GL_PACK_SKIP_ROWS,
            GL_PACK_SKIP_PIXELS,
            GL_PACK_IMAGE_HEIGHT,
            GL_PACK_SKIP_IMAGES,
            GL_PACK_SWAP_BYTES,
            GL_PACK_LSB_FIRST,
        };
        constexpr int pixelStoreTotal = sizeof(pixelStores) / sizeof(pixelStores[0]);
    } // namespace

    void StateBlock::capture(const Functions& gl, bool compatibilityProfile, int textureUnits, int imageUnitCount)
    {
        static_assert(capabilityTotal <= capabilityCount);
        static_assert(pixelStoreTotal == pixelStoreCount);

        compatibility = compatibilityProfile;
        units         = std::clamp(textureUnits, 0, maxUnits);

        gl.GetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        for (int i = 0; i < units; i++)
        {
            gl.ActiveTexture(GL_TEXTURE0 + i);
            gl.GetIntegerv(GL_TEXTURE_BINDING_2D, &textures2d[i]);
            gl.GetIntegerv(GL_TEXTURE_BINDING_3D, &textures3d[i]);
            if (!es)
                gl.GetIntegerv(GL_TEXTURE_BINDING_1D, &textures1d[i]);
            gl.GetIntegerv(GL_SAMPLER_BINDING, &samplers[i]);
        }
        gl.ActiveTexture(activeTexture);

        images = std::clamp(imageUnitCount, 0, maxImageUnits);
        for (int i = 0; i < images; i++)
        {
            gl.GetIntegeri_v(GL_IMAGE_BINDING_NAME, i, &imageUnits[i].name);
            gl.GetIntegeri_v(GL_IMAGE_BINDING_LEVEL, i, &imageUnits[i].level);
            gl.GetIntegeri_v(GL_IMAGE_BINDING_LAYERED, i, &imageUnits[i].layered);
            gl.GetIntegeri_v(GL_IMAGE_BINDING_LAYER, i, &imageUnits[i].layer);
            gl.GetIntegeri_v(GL_IMAGE_BINDING_ACCESS, i, &imageUnits[i].access);
            gl.GetIntegeri_v(GL_IMAGE_BINDING_FORMAT, i, &imageUnits[i].format);
        }

        gl.GetIntegerv(GL_CURRENT_PROGRAM, &program);
        gl.GetIntegerv(GL_VERTEX_ARRAY_BINDING, &vertexArray);
        gl.GetIntegerv(GL_UNIFORM_BUFFER_BINDING, &uniformBuffer);
        gl.GetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 0, &uniformBuffer0);
        gl.GetInteger64i_v(GL_UNIFORM_BUFFER_START, 0, &uniformBuffer0Start);
        gl.GetInteger64i_v(GL_UNIFORM_BUFFER_SIZE, 0, &uniformBuffer0Size);
        gl.GetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 8, &uniformBuffer8);
        gl.GetInteger64i_v(GL_UNIFORM_BUFFER_START, 8, &uniformBuffer8Start);
        gl.GetInteger64i_v(GL_UNIFORM_BUFFER_SIZE, 8, &uniformBuffer8Size);
        gl.GetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pixelPackBuffer);
        gl.GetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &pixelUnpackBuffer);
        gl.GetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer);

        gl.GetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFramebuffer);
        gl.GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFramebuffer);
        // the draw and read buffers of the default framebuffer are its state: vkPost sets them to the back buffer
        gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
        gl.GetIntegerv(es ? GL_DRAW_BUFFER0 : GL_DRAW_BUFFER, &defaultDrawBuffer);
        gl.GetIntegerv(GL_READ_BUFFER, &defaultReadBuffer);
        // (a picture off the screen has one buffer, which Mesa calls the front buffer; OpenGL ES only knows the back buffer)
        for (GLint* buffer : {&defaultDrawBuffer, &defaultReadBuffer})
            if (es && *buffer != GL_NONE)
                *buffer = GL_BACK;

        gl.GetIntegerv(GL_VIEWPORT, viewport);
        gl.GetIntegerv(GL_SCISSOR_BOX, scissorBox);

        for (int i = 0; i < pixelStoreTotal; i++)
        {
            if (!es || inEs(pixelStores[i]))
                gl.GetIntegerv(pixelStores[i], &pixelStore[i]);
        }

        for (int i = 0; i < capabilityTotal; i++)
        {
            const bool exists = es ? !desktopOnly(capabilities[i]) : (capabilities[i] != GL_ALPHA_TEST || compatibility);
            enabled[i]        = exists ? gl.IsEnabled(capabilities[i]) : GL_FALSE;
        }
        if (es && srgbControl)
        {
            srgbWrites = gl.IsEnabled(GL_FRAMEBUFFER_SRGB);
        }
        for (GLuint i = 0; i < 8; i++)
        {
            clipDistance[i] = es ? GL_FALSE : gl.IsEnabled(GL_CLIP_DISTANCE0 + i);
        }
        for (GLuint i = 0; i < maxDrawBuffers; i++)
        {
            blendEnabled[i] = gl.IsEnabledi(GL_BLEND, i);
            gl.GetIntegeri_v(GL_BLEND_SRC_RGB, i, &blendSrcRgb[i]);
            gl.GetIntegeri_v(GL_BLEND_DST_RGB, i, &blendDstRgb[i]);
            gl.GetIntegeri_v(GL_BLEND_SRC_ALPHA, i, &blendSrcAlpha[i]);
            gl.GetIntegeri_v(GL_BLEND_DST_ALPHA, i, &blendDstAlpha[i]);
            gl.GetIntegeri_v(GL_BLEND_EQUATION_RGB, i, &blendEqRgb[i]);
            gl.GetIntegeri_v(GL_BLEND_EQUATION_ALPHA, i, &blendEqAlpha[i]);
            gl.GetBooleani_v(GL_COLOR_WRITEMASK, i, colorMask[i]);
        }

        polygonMode[0] = polygonMode[1] = GL_FILL;
        if (!es)
            gl.GetIntegerv(GL_POLYGON_MODE, polygonMode);
        gl.GetIntegerv(GL_STENCIL_WRITEMASK, &stencilFrontWriteMask);
        gl.GetIntegerv(GL_STENCIL_BACK_WRITEMASK, &stencilBackWriteMask);
        gl.GetIntegerv(GL_STENCIL_FUNC, &stencilFrontFunc);
        gl.GetIntegerv(GL_STENCIL_REF, &stencilFrontRef);
        gl.GetIntegerv(GL_STENCIL_VALUE_MASK, &stencilFrontValueMask);
        gl.GetIntegerv(GL_STENCIL_BACK_FUNC, &stencilBackFunc);
        gl.GetIntegerv(GL_STENCIL_BACK_REF, &stencilBackRef);
        gl.GetIntegerv(GL_STENCIL_BACK_VALUE_MASK, &stencilBackValueMask);
        gl.GetIntegerv(GL_STENCIL_FAIL, &stencilFrontFail);
        gl.GetIntegerv(GL_STENCIL_PASS_DEPTH_FAIL, &stencilFrontDepthFail);
        gl.GetIntegerv(GL_STENCIL_PASS_DEPTH_PASS, &stencilFrontPass);
        gl.GetIntegerv(GL_STENCIL_BACK_FAIL, &stencilBackFail);
        gl.GetIntegerv(GL_STENCIL_BACK_PASS_DEPTH_FAIL, &stencilBackDepthFail);
        gl.GetIntegerv(GL_STENCIL_BACK_PASS_DEPTH_PASS, &stencilBackPass);
        gl.GetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
        gl.GetIntegeri_v(GL_SAMPLE_MASK_VALUE, 0, &sampleMask);
        if (gl.ClipControl)
        {
            gl.GetIntegerv(GL_CLIP_ORIGIN, &clipOrigin);
            gl.GetIntegerv(GL_CLIP_DEPTH_MODE, &clipDepthMode);
        }
    }

    void StateBlock::setDefaults(const Functions& gl) const
    {
        for (int i = 0; i < capabilityTotal; i++)
        {
            if (enabled[i])
                gl.Disable(capabilities[i]);
        }
        for (GLuint i = 0; i < 8; i++)
        {
            if (clipDistance[i])
                gl.Disable(GL_CLIP_DISTANCE0 + i);
        }
        gl.Disable(GL_BLEND);
        gl.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        if (!es)
            gl.PolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        // OpenGL ES encodes writes into sRGB images unless that is switched off (GL_EXT_sRGB_write_control)
        if (es && srgbControl && !srgbWrites)
            gl.Enable(GL_FRAMEBUFFER_SRGB);
        gl.StencilMaskSeparate(GL_FRONT_AND_BACK, 0xFF);
        if (gl.ClipControl)
        {
            gl.ClipControl(GL_LOWER_LEFT, GL_NEGATIVE_ONE_TO_ONE);
        }
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        for (int i = 0; i < pixelStoreTotal; i++)
        {
            const GLint value = (pixelStores[i] == GL_UNPACK_ALIGNMENT || pixelStores[i] == GL_PACK_ALIGNMENT) ? 4 : 0;
            if (pixelStore[i] != value && (!es || inEs(pixelStores[i])))
                gl.PixelStorei(pixelStores[i], value);
        }
    }

    void StateBlock::restore(const Functions& gl) const
    {
        for (int i = 0; i < units; i++)
        {
            gl.ActiveTexture(GL_TEXTURE0 + i);
            gl.BindTexture(GL_TEXTURE_2D, textures2d[i]);
            gl.BindTexture(GL_TEXTURE_3D, textures3d[i]);
            if (!es)
                gl.BindTexture(GL_TEXTURE_1D, textures1d[i]);
            gl.BindSampler(i, samplers[i]);
        }
        gl.ActiveTexture(activeTexture);
        for (int i = 0; i < images; i++)
        {
            const ImageUnit& unit = imageUnits[i];
            // the format of an unused unit is GL_R8 (the initial value); a texture that is gone can't be bound again
            gl.BindImageTexture(i,
                                unit.name,
                                unit.level,
                                unit.layered ? GL_TRUE : GL_FALSE,
                                unit.layer,
                                unit.access ? unit.access : GL_READ_ONLY,
                                unit.format ? unit.format : GL_R8);
        }

        if (uniformBuffer0Start == 0 && uniformBuffer0Size == 0)
            gl.BindBufferBase(GL_UNIFORM_BUFFER, 0, uniformBuffer0);
        else
            gl.BindBufferRange(GL_UNIFORM_BUFFER, 0, uniformBuffer0, uniformBuffer0Start, uniformBuffer0Size);
        if (uniformBuffer8Start == 0 && uniformBuffer8Size == 0)
            gl.BindBufferBase(GL_UNIFORM_BUFFER, 8, uniformBuffer8);
        else
            gl.BindBufferRange(GL_UNIFORM_BUFFER, 8, uniformBuffer8, uniformBuffer8Start, uniformBuffer8Size);
        // glBindBufferBase and glBindBufferRange also set the general binding, so it comes after them
        gl.BindBuffer(GL_UNIFORM_BUFFER, uniformBuffer);
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, pixelPackBuffer);
        gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, pixelUnpackBuffer);
        gl.BindRenderbuffer(GL_RENDERBUFFER, renderbuffer);
        gl.BindVertexArray(vertexArray);
        gl.UseProgram(program);

        gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
        drawBuffer(gl, defaultDrawBuffer);
        gl.ReadBuffer(defaultReadBuffer);
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER, readFramebuffer);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFramebuffer);

        gl.Viewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        gl.Scissor(scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]);

        for (int i = 0; i < pixelStoreTotal; i++)
        {
            if (!es || inEs(pixelStores[i]))
                gl.PixelStorei(pixelStores[i], pixelStore[i]);
        }
        if (es && srgbControl && !srgbWrites)
            gl.Disable(GL_FRAMEBUFFER_SRGB);

        for (int i = 0; i < capabilityTotal; i++)
        {
            if (enabled[i])
                gl.Enable(capabilities[i]);
        }
        for (GLuint i = 0; i < 8; i++)
        {
            if (clipDistance[i])
                gl.Enable(GL_CLIP_DISTANCE0 + i);
        }
        for (GLuint i = 0; i < maxDrawBuffers; i++)
        {
            if (blendEnabled[i])
                gl.Enablei(GL_BLEND, i);
            else
                gl.Disablei(GL_BLEND, i);
            gl.BlendFuncSeparatei(i, blendSrcRgb[i], blendDstRgb[i], blendSrcAlpha[i], blendDstAlpha[i]);
            gl.BlendEquationSeparatei(i, blendEqRgb[i], blendEqAlpha[i]);
            gl.ColorMaski(i, colorMask[i][0], colorMask[i][1], colorMask[i][2], colorMask[i][3]);
        }

        if (es)
        {
            // no polygon modes
        }
        else if (compatibility)
        {
            gl.PolygonMode(GL_FRONT, polygonMode[0]);
            gl.PolygonMode(GL_BACK, polygonMode[1]);
        }
        else
        {
            gl.PolygonMode(GL_FRONT_AND_BACK, polygonMode[0]);
        }
        gl.StencilFuncSeparate(GL_FRONT, stencilFrontFunc, stencilFrontRef, stencilFrontValueMask);
        gl.StencilFuncSeparate(GL_BACK, stencilBackFunc, stencilBackRef, stencilBackValueMask);
        gl.StencilOpSeparate(GL_FRONT, stencilFrontFail, stencilFrontDepthFail, stencilFrontPass);
        gl.StencilOpSeparate(GL_BACK, stencilBackFail, stencilBackDepthFail, stencilBackPass);
        gl.StencilMaskSeparate(GL_FRONT, stencilFrontWriteMask);
        gl.StencilMaskSeparate(GL_BACK, stencilBackWriteMask);
        gl.DepthMask(depthMask);
        gl.SampleMaski(0, sampleMask);
        if (gl.ClipControl)
        {
            gl.ClipControl(clipOrigin, clipDepthMode);
        }
    }
} // namespace vkPost::gl
