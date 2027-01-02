// ReShade FX effects for OpenGL: compiled with ReShade's own GLSL code generator, run with ReShade's semantics
// (passes that render to the back buffer see what earlier passes wrote there)

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <unordered_map>

#include "gl_common.hpp"

#include "config.hpp"
#include "logger.hpp"
#include "program_end.hpp"
#include "reshade_common.hpp"
#include "reshade_uniforms.hpp"

#include "reshade/effect_codegen.hpp"
#include "reshade/effect_parser.hpp"
#include "reshade/effect_preprocessor.hpp"

namespace vkPost::gl
{
    namespace
    {
        GLenum convertFormat(reshadefx::effect::texture_format format)
        {
            using reshadefx::effect::texture_format;
            switch (format)
            {
                case texture_format::r8: return GL_R8;
                case texture_format::r16: return GL_R16;
                case texture_format::r16f: return GL_R16F;
                case texture_format::r32f: return GL_R32F;
                case texture_format::r32u: return GL_R32UI;
                case texture_format::r32i: return GL_R32I;
                case texture_format::rg8: return GL_RG8;
                case texture_format::rg16: return GL_RG16;
                case texture_format::rg16f: return GL_RG16F;
                case texture_format::rg32f: return GL_RG32F;
                case texture_format::rgba8: return GL_RGBA8;
                case texture_format::rgba16: return GL_RGBA16;
                case texture_format::rgba16f: return GL_RGBA16F;
                case texture_format::rgba32f: return GL_RGBA32F;
                case texture_format::rgba32u: return GL_RGBA32UI;
                case texture_format::rgba32i: return GL_RGBA32I;
                case texture_format::rgb10a2: return GL_RGB10_A2;
                case texture_format::rg11b10f: return GL_R11F_G11F_B10F;
                default: return GL_NONE;
            }
        }

        // all levels of a 2D texture to zero; 1D and 3D textures are written only by compute shaders, which write what they
        // read in the shaders that use them
        void clearTexture(Device& device, const Image& image)
        {
            if (image.target != GL_TEXTURE_2D)
                return;
            Functions& gl = *device;
            gl.BindFramebuffer(GL_FRAMEBUFFER, device.framebuffer);
            const GLenum attachment = GL_COLOR_ATTACHMENT0;
            for (GLuint i = 1; i < 8; i++)
                gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, 0, 0);
            gl.DrawBuffers(1, &attachment);
            for (uint32_t level = 0; level < image.levels; level++)
            {
                gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image.texture, GLint(level));
                if (image.format == GL_R32UI || image.format == GL_RGBA32UI)
                {
                    const GLuint zero[4] = {};
                    gl.ClearBufferuiv(GL_COLOR, 0, zero);
                }
                else if (image.format == GL_R32I || image.format == GL_RGBA32I)
                {
                    const GLint zero[4] = {};
                    gl.ClearBufferiv(GL_COLOR, 0, zero);
                }
                else
                {
                    const GLfloat zero[4] = {};
                    gl.ClearBufferfv(GL_COLOR, 0, zero);
                }
            }
            gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        }

        GLenum convertBlendFactor(reshadefx::effect::blend_factor factor)
        {
            using reshadefx::effect::blend_factor;
            switch (factor)
            {
                case blend_factor::zero: return GL_ZERO;
                case blend_factor::one: return GL_ONE;
                case blend_factor::source_color: return GL_SRC_COLOR;
                case blend_factor::one_minus_source_color: return GL_ONE_MINUS_SRC_COLOR;
                case blend_factor::dest_color: return GL_DST_COLOR;
                case blend_factor::one_minus_dest_color: return GL_ONE_MINUS_DST_COLOR;
                case blend_factor::source_alpha: return GL_SRC_ALPHA;
                case blend_factor::one_minus_source_alpha: return GL_ONE_MINUS_SRC_ALPHA;
                case blend_factor::dest_alpha: return GL_DST_ALPHA;
                case blend_factor::one_minus_dest_alpha: return GL_ONE_MINUS_DST_ALPHA;
                default: return GL_ZERO;
            }
        }

        GLenum convertBlendOp(reshadefx::effect::blend_op op)
        {
            using reshadefx::effect::blend_op;
            switch (op)
            {
                case blend_op::add: return GL_FUNC_ADD;
                case blend_op::subtract: return GL_FUNC_SUBTRACT;
                case blend_op::reverse_subtract: return GL_FUNC_REVERSE_SUBTRACT;
                case blend_op::min: return GL_MIN;
                case blend_op::max: return GL_MAX;
                default: return GL_FUNC_ADD;
            }
        }

        GLenum convertStencilFunc(reshadefx::effect::stencil_func func)
        {
            using reshadefx::effect::stencil_func;
            switch (func)
            {
                case stencil_func::never: return GL_NEVER;
                case stencil_func::less: return GL_LESS;
                case stencil_func::equal: return GL_EQUAL;
                case stencil_func::less_equal: return GL_LEQUAL;
                case stencil_func::greater: return GL_GREATER;
                case stencil_func::not_equal: return GL_NOTEQUAL;
                case stencil_func::greater_equal: return GL_GEQUAL;
                case stencil_func::always: return GL_ALWAYS;
                default: return GL_ALWAYS;
            }
        }

        GLenum convertStencilOp(reshadefx::effect::stencil_op op)
        {
            using reshadefx::effect::stencil_op;
            switch (op)
            {
                case stencil_op::zero: return GL_ZERO;
                case stencil_op::keep: return GL_KEEP;
                case stencil_op::replace: return GL_REPLACE;
                case stencil_op::increment_saturate: return GL_INCR;
                case stencil_op::decrement_saturate: return GL_DECR;
                case stencil_op::invert: return GL_INVERT;
                case stencil_op::increment: return GL_INCR_WRAP;
                case stencil_op::decrement: return GL_DECR_WRAP;
                default: return GL_KEEP;
            }
        }

        GLenum convertTopology(reshadefx::effect::primitive_topology topology)
        {
            using reshadefx::effect::primitive_topology;
            switch (topology)
            {
                case primitive_topology::point_list: return GL_POINTS;
                case primitive_topology::line_list: return GL_LINES;
                case primitive_topology::line_strip: return GL_LINE_STRIP;
                case primitive_topology::triangle_strip: return GL_TRIANGLE_STRIP;
                case primitive_topology::triangle_list:
                default: return GL_TRIANGLES;
            }
        }

        GLint convertAddressMode(reshadefx::effect::texture_address_mode mode)
        {
            using reshadefx::effect::texture_address_mode;
            switch (mode)
            {
                case texture_address_mode::wrap: return GL_REPEAT;
                case texture_address_mode::mirror: return GL_MIRRORED_REPEAT;
                case texture_address_mode::clamp: return GL_CLAMP_TO_EDGE;
                case texture_address_mode::border: return GL_CLAMP_TO_BORDER;
            }
            return GL_REPEAT;
        }

        // GL_TEXTURE_MIN_FILTER and GL_TEXTURE_MAG_FILTER of a ReShade filter mode
        void convertFilter(reshadefx::effect::filter_mode filter, GLint& minFilter, GLint& magFilter)
        {
            // the filter_mode values are D3D's: bit 0 mip linear, bit 2 mag linear, bit 4 min linear
            const uint32_t bits = static_cast<uint32_t>(filter);
            const bool     mip  = bits & 0x1;
            const bool     mag  = bits & 0x4;
            const bool     min  = bits & 0x10;
            magFilter           = mag ? GL_LINEAR : GL_NEAREST;
            minFilter =
                min ? (mip ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST) : (mip ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST);
        }

        class ReshadeEffect : public Effect
        {
        public:
            ReshadeEffect(Device& device, Config* config, const std::string& effectName, uint32_t width, uint32_t height, GLenum format, bool hudAlpha) :
                width(width), height(height), format(format)
            {
                const std::string shaderFile = reshadeShaderFile(config, effectName);

                ReshadeTarget target;
                target.width    = width;
                target.height   = height;
                target.hudAlpha = hudAlpha;
                switch (format)
                {
                    case GL_RGB10_A2:
                        target.bitDepth    = "10";
                        target.colorFormat = "24";
                        break;
                    case GL_RGBA16F:
                        target.bitDepth    = "16";
                        target.colorFormat = "10";
                        target.colorSpace  = "2";
                        break;
                    default: target.colorFormat = "28"; break;
                }
                // like ReShade: 0x10000 for OpenGL, with the version in the low bits (0x14600 for 4.6)
                char renderer[16];
                std::snprintf(renderer, sizeof(renderer), "0x%X", 0x10000 | (device.major << 12) | (device.minor << 8));
                target.renderer = renderer;

                reshadefx::preprocessor preprocessor;
                preprocessReshadeShader(preprocessor, config, effectName, target);

                reshadefx::parser parser;
                parser.set_codegen_glsl(false /* OpenGL semantics */,
                                        false /* debug info */,
                                        true /* uniforms to spec constants */,
                                        false /* 16 bit types */,
                                        true /* flip vertex shader, like ReShade for OpenGL */,
                                        device.es /* OpenGL ES has no 1D textures: 2D textures one texel high */);
                const bool                parsed  = parser.parse(preprocessor.output());
                const reshadefx::codegen* codegen = parser.output();

                const std::string errors = parser.errors();
                // the parser reports some errors (e.g. sampling a render target of the same pass) without failing
                if (!parsed || errors.find(": error") != std::string::npos)
                {
                    throw std::runtime_error("failed to compile " + shaderFile + " for effect " + effectName + ":\n" + errors);
                }
                if (!errors.empty())
                {
                    Logger::warn(errors);
                }
                if (!codegen)
                {
                    throw std::runtime_error("failed to compile " + shaderFile + " for effect " + effectName + ": no code generated");
                }
                module = codegen->module();
                limitMipLevels(module);
                if (module.techniques.empty())
                {
                    throw std::runtime_error("shader " + shaderFile + " for effect " + effectName + " does not contain a technique");
                }
                technique = reshadeTechniqueIndex(module, config, effectName);
                passList  = reshadePassList(module, technique);
                setupPending = passList.setupCount > 0;
                if (passList.techniques.size() > 1)
                {
                    std::string names;
                    for (const auto& name : passList.techniques)
                        names += (names.empty() ? "" : ", ") + name;
                    Logger::info("effect " + effectName + " runs the techniques " + names);
                }
                // the same limits as the Vulkan layer, so that an effect does the same in both
                for (const auto& texture : module.textures)
                {
                    if (texture.type != reshadefx::effect::texture_type::texture_2d && !texture.semantic.empty())
                    {
                        throw std::runtime_error("shader " + shaderFile + " uses the " + texture.semantic + " texture as 1D or 3D texture "
                                                 + texture.name);
                    }
                    if (texture.type != reshadefx::effect::texture_type::texture_2d
                        && std::any_of(texture.annotations.begin(), texture.annotations.end(), [](const auto& a) { return a.name == "source"; }))
                    {
                        throw std::runtime_error("texture " + texture.name + " loads an image file, which vkPost only does for 2D textures");
                    }
                    if (texture.semantic.empty() && convertFormat(texture.format) == GL_NONE)
                    {
                        throw std::runtime_error("shader " + shaderFile + " uses an unsupported texture format for " + texture.name);
                    }
                    using format = reshadefx::effect::texture_format;
                    if (device.es && !device.norm16 && texture.semantic.empty()
                        && (texture.format == format::r16 || texture.format == format::rg16 || texture.format == format::rgba16))
                    {
                        throw std::runtime_error("shader " + shaderFile + " uses a 16-bit normalized texture (" + texture.name
                                                 + "), which this OpenGL ES driver doesn't have (GL_EXT_texture_norm16)");
                    }
                }
                // OpenGL ES stores only to some formats (compute shaders, ReShade's storage objects), checked for the passes
                // that run (the file's other techniques can use other formats)
                if (device.es)
                {
                    for (const auto& binding : [&] {
                             std::vector<reshadefx::effect::storage_binding> used;
                             for (const auto* pass : passList.passes)
                                 used.insert(used.end(), pass->storage_bindings.begin(), pass->storage_bindings.end());
                             return used;
                         }())
                    {
                        const auto& storage = module.storages[binding.index];
                        const auto texture = std::find_if(module.textures.begin(), module.textures.end(),
                                                          [&](const auto& t) { return t.unique_name == storage.texture_name; });
                        if (texture == module.textures.end())
                            continue;
                        using format = reshadefx::effect::texture_format;
                        switch (texture->format)
                        {
                            case format::rgba8:
                            case format::rgba16f:
                            case format::rgba32f:
                            case format::r32f:
                            case format::r32i:
                            case format::r32u:
                            case format::rgba32i:
                            case format::rgba32u: break;
                            case format::r8:
                            case format::rg8:
                            case format::r16f:
                            case format::rg16f:
                            case format::rg32f:
                            case format::rgb10a2:
                                if (device.imageFormats)
                                    break;
                                [[fallthrough]];
                            case format::r16:
                            case format::rg16:
                            case format::rgba16:
                                if (device.imageFormats && device.norm16)
                                    break;
                                [[fallthrough]];
                            default:
                                throw std::runtime_error("shader " + shaderFile + " stores to the texture " + texture->name
                                                         + " in a format that this OpenGL ES driver can't store to (it can RGBA8, RGBA16F, "
                                                           "RGBA32F, R32F, R32I, R32U, RGBA32I and RGBA32U, the others with GL_NV_image_formats)");
                        }
                    }
                }
                checkReshadeTextureFiles(module, config, effectName);

                // the values set in the config, as the 'SPEC_CONSTANT_<ID>' macros of ReShade's GLSL code
                std::string defines;
                settingsList = reshadeSettings(module, config, effectName);
                for (const auto& [id, bits] : reshadeSpecConstants(module, config, effectName))
                {
                    defines += "#define SPEC_CONSTANT_" + std::to_string(id) + " " + std::to_string(bits) + "u\n";
                }

                try
                {
                    createPrograms(device, *codegen, defines, shaderFile);
                    createResources(device, config, effectName);
                }
                catch (...)
                {
                    destroy(device);
                    throw;
                }

                uniforms = createReshadeUniforms(module, config);
                uniformData.assign(module.total_uniform_size, 0);
            }

            bool usesOriginal() const override
            {
                return std::any_of(module.textures.begin(), module.textures.end(), [](const auto& t) { return t.semantic == originalSemantic; });
            }

            void apply(Device& device, const Image& input, const Image& output) override
            {
                Functions& gl = *device;
                depthTexture  = device.depthTexture;
                original      = device.original.texture ? device.original : input;

                if (!uniformData.empty())
                {
                    for (auto& uniform : uniforms)
                    {
                        uniform->setDepthReady(depthTexture != 0);
                        uniform->update(uniformData.data());
                    }
                    gl.BindBuffer(GL_UNIFORM_BUFFER, uniformBuffer);
                    // a new store every frame, so that the driver doesn't wait for the last frame's draws
                    gl.BufferData(GL_UNIFORM_BUFFER, uniformData.size(), uniformData.data(), GL_STREAM_DRAW);
                    gl.BindBufferBase(GL_UNIFORM_BUFFER, 0, uniformBuffer);
                }

                // the back buffer of the passes starts out as the input, and passes see what earlier ones wrote there
                gl.CopyImageSubData(input.texture, GL_TEXTURE_2D, 0, 0, 0, 0, output.texture, GL_TEXTURE_2D, 0, 0, 0, 0, width, height, 1);
                const Image* color        = &input;
                bool         stencilClear = true;

                // passes of hidden techniques that run once (they fill textures), before the first frame
                const size_t first = setupPending ? 0 : passList.setupCount;
                setupPending       = false;
                for (size_t p = first; p < passList.passes.size(); p++)
                {
                    const auto& pass         = *passList.passes[p];
                    const bool  toBackBuffer = pass.cs_entry_point.empty() && pass.render_target_names[0].empty();

                    gl.UseProgram(programs[p]);

                    for (const auto& binding : pass.sampler_bindings)
                    {
                        const reshadefx::effect::sampler& info = module.samplers[binding.index];
                        gl.ActiveTexture(GL_TEXTURE0 + binding.entry_point_binding);
                        gl.BindTexture(targetFor(info), textureFor(info, *color));
                        gl.BindSampler(binding.entry_point_binding, samplers[binding.index]);
                    }

                    if (!pass.cs_entry_point.empty())
                    {
                        // storage objects: one level of a texture each, as image units
                        for (const auto& binding : pass.storage_bindings)
                        {
                            const auto&  storage = module.storages[binding.index];
                            const Image& image   = textures.at(storage.texture_name);
                            gl.BindImageTexture(binding.entry_point_binding,
                                                image.texture,
                                                storage.level,
                                                image.target == GL_TEXTURE_3D ? GL_TRUE : GL_FALSE,
                                                0,
                                                GL_READ_WRITE,
                                                image.format);
                        }
                        // what earlier passes rendered or stored is read here, and what this one stores is read later
                        gl.MemoryBarrier(GL_ALL_BARRIER_BITS);
                        gl.DispatchCompute(pass.viewport_width, pass.viewport_height, std::max<uint32_t>(pass.viewport_dispatch_z, 1));
                        watchForEnd(true);
                        gl.MemoryBarrier(GL_ALL_BARRIER_BITS);
                        for (const auto& binding : pass.storage_bindings)
                        {
                            gl.BindImageTexture(binding.entry_point_binding, 0, 0, GL_FALSE, 0, GL_READ_WRITE, GL_RGBA8);
                        }
                        if (pass.generate_mipmaps)
                        {
                            for (const auto& binding : pass.storage_bindings)
                            {
                                const auto&  storage = module.storages[binding.index];
                                const Image& image   = textures.at(storage.texture_name);
                                if (storage.level == 0 && image.levels > 1)
                                {
                                    gl.ActiveTexture(GL_TEXTURE0);
                                    gl.BindTexture(image.target, image.texture);
                                    gl.GenerateMipmap(image.target);
                                }
                            }
                        }
                        continue;
                    }

                    std::vector<GLuint> targets;
                    uint32_t            viewportWidth  = pass.viewport_width ? pass.viewport_width : width;
                    uint32_t            viewportHeight = pass.viewport_height ? pass.viewport_height : height;
                    if (toBackBuffer)
                    {
                        targets.push_back(pass.srgb_write_enable ? output.srgbView : output.texture);
                    }
                    else
                    {
                        for (const auto& name : pass.render_target_names)
                        {
                            if (name.empty())
                                break;
                            const Image& image = textures.at(name);
                            targets.push_back(pass.srgb_write_enable ? image.srgbView : image.texture);
                        }
                    }

                    // the stencil buffer is used by the passes of the full size, cleared before the first of them
                    const bool withStencil = viewportWidth == width && viewportHeight == height;
                    bindRenderTargets(device, targets, viewportWidth, viewportHeight, withStencil ? stencil : 0);
                    if (withStencil && stencilClear)
                    {
                        gl.ClearBufferfi(GL_DEPTH_STENCIL, 0, 1.0f, 0);
                        stencilClear = false;
                    }

                    if (pass.srgb_write_enable)
                        setSrgbWrites(device, true);

                    for (GLuint i = 0; i < targets.size(); i++)
                    {
                        const uint8_t mask = pass.render_target_write_mask[i];
                        gl.ColorMaski(i, mask & 1, (mask >> 1) & 1, (mask >> 2) & 1, (mask >> 3) & 1);
                        if (pass.blend_enable[i])
                        {
                            gl.Enablei(GL_BLEND, i);
                            gl.BlendFuncSeparatei(i,
                                                  convertBlendFactor(pass.source_color_blend_factor[i]),
                                                  convertBlendFactor(pass.dest_color_blend_factor[i]),
                                                  convertBlendFactor(pass.source_alpha_blend_factor[i]),
                                                  convertBlendFactor(pass.dest_alpha_blend_factor[i]));
                            gl.BlendEquationSeparatei(i, convertBlendOp(pass.color_blend_op[i]), convertBlendOp(pass.alpha_blend_op[i]));
                        }
                    }

                    if (pass.clear_render_targets)
                    {
                        const GLfloat zero[] = {0.0f, 0.0f, 0.0f, 0.0f};
                        for (GLint i = 0; i < static_cast<GLint>(targets.size()); i++)
                        {
                            gl.ClearBufferfv(GL_COLOR, i, zero);
                        }
                    }

                    if (pass.stencil_enable && withStencil)
                    {
                        gl.Enable(GL_STENCIL_TEST);
                        gl.StencilFuncSeparate(GL_FRONT_AND_BACK,
                                               convertStencilFunc(pass.stencil_comparison_func),
                                               pass.stencil_reference_value,
                                               pass.stencil_read_mask);
                        gl.StencilOpSeparate(GL_FRONT_AND_BACK,
                                             convertStencilOp(pass.stencil_fail_op),
                                             convertStencilOp(pass.stencil_depth_fail_op),
                                             convertStencilOp(pass.stencil_pass_op));
                        gl.StencilMaskSeparate(GL_FRONT_AND_BACK, pass.stencil_write_mask);
                    }

                    gl.BindVertexArray(device.emptyVao);
                    gl.DrawArrays(convertTopology(pass.topology), 0, pass.num_vertices);
                    watchForEnd(true);

                    // back to the state the runtime gave us
                    for (GLuint i = 0; i < targets.size(); i++)
                    {
                        gl.ColorMaski(i, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                        gl.Disablei(GL_BLEND, i);
                    }
                    gl.Disable(GL_STENCIL_TEST);
                    gl.StencilMaskSeparate(GL_FRONT_AND_BACK, 0xFF);
                    setSrgbWrites(device, false);

                    if (toBackBuffer)
                    {
                        // later passes sample what this one wrote
                        if (p + 1 < passList.passes.size())
                        {
                            gl.CopyImageSubData(
                                output.texture, GL_TEXTURE_2D, 0, 0, 0, 0, backBufferCopy.texture, GL_TEXTURE_2D, 0, 0, 0, 0, width, height, 1);
                            color = &backBufferCopy;
                        }
                    }
                    else if (pass.generate_mipmaps)
                    {
                        // passes can opt out of mip map generation with GenerateMipMaps = false (ReShade 5+)
                        for (const auto& name : pass.render_target_names)
                        {
                            if (name.empty())
                                break;
                            const Image& image = textures.at(name);
                            if (image.levels > 1)
                            {
                                gl.ActiveTexture(GL_TEXTURE0);
                                gl.BindTexture(image.target, image.texture);
                                gl.GenerateMipmap(image.target);
                            }
                        }
                    }
                }
            }

            const std::vector<Setting>* settings() const override
            {
                return &settingsList;
            }

            int imageUnits() const override
            {
                int units = 0;
                for (const auto* pass : passList.passes)
                {
                    for (const auto& binding : pass->storage_bindings)
                        units = std::max(units, static_cast<int>(binding.entry_point_binding) + 1);
                }
                return units;
            }

            void destroy(Device& device) override
            {
                Functions& gl = *device;
                for (auto& [key, program] : programCache)
                {
                    gl.DeleteProgram(program);
                }
                programCache.clear();
                programs.clear();
                for (auto& [name, image] : textures)
                {
                    destroyImage(device, image);
                }
                textures.clear();
                destroyImage(device, backBufferCopy);
                destroyImage(device, depthPlaceholder);
                if (!samplers.empty())
                {
                    gl.DeleteSamplers(static_cast<GLsizei>(samplers.size()), samplers.data());
                    samplers.clear();
                }
                if (stencil)
                {
                    gl.DeleteRenderbuffers(1, &stencil);
                    stencil = 0;
                }
                if (uniformBuffer)
                {
                    gl.DeleteBuffers(1, &uniformBuffer);
                    uniformBuffer = 0;
                }
            }

        private:
            std::vector<Setting> settingsList;
            void createPrograms(Device& device, const reshadefx::codegen& codegen, const std::string& defines, const std::string& shaderFile)
            {
                for (const auto* passPointer : passList.passes)
                {
                    const auto&       pass = *passPointer;
                    const std::string key  = pass.cs_entry_point.empty() ? pass.vs_entry_point + "|" + pass.ps_entry_point : "cs|" + pass.cs_entry_point;
                    auto              it   = programCache.find(key);
                    if (it == programCache.end() && !pass.cs_entry_point.empty())
                    {
                        std::string computeCode, assembly, errors;
                        if (!codegen.assemble_code_for_entry_point(pass.cs_entry_point, computeCode, assembly, errors))
                        {
                            throw std::runtime_error("failed to generate the code of pass " + pass.name + " of " + shaderFile + ": " + errors);
                        }
                        GLuint program = createComputeProgram(device, computeCode, defines, shaderFile + " (pass " + pass.name + ")");
                        it             = programCache.emplace(key, program).first;
                    }
                    else if (it == programCache.end())
                    {
                        std::string vertexCode, fragmentCode, assembly, errors;
                        if (!codegen.assemble_code_for_entry_point(pass.vs_entry_point, vertexCode, assembly, errors)
                            || !codegen.assemble_code_for_entry_point(pass.ps_entry_point, fragmentCode, assembly, errors))
                        {
                            throw std::runtime_error("failed to generate the code of pass " + pass.name + " of " + shaderFile + ": " + errors);
                        }
                        GLuint program = createProgram(device, vertexCode, fragmentCode, defines, shaderFile + " (pass " + pass.name + ")");
                        it             = programCache.emplace(key, program).first;
                    }
                    programs.push_back(it->second);
                }
            }

            void createResources(Device& device, Config* config, const std::string& effectName)
            {
                Functions& gl = *device;

                for (const auto& texture : module.textures)
                {
                    if (!texture.semantic.empty())
                    {
                        continue; // COLOR is the image of the chain, DEPTH a placeholder
                    }
                    // OpenGL ES has no 1D textures: there they are 2D textures one texel high (the shader code says so too)
                    const GLenum target = texture.type == reshadefx::effect::texture_type::texture_1d   ? (device.es ? GL_TEXTURE_2D : GL_TEXTURE_1D)
                                          : texture.type == reshadefx::effect::texture_type::texture_3d ? GL_TEXTURE_3D
                                                                                                        : GL_TEXTURE_2D;
                    const uint32_t height = texture.type == reshadefx::effect::texture_type::texture_1d ? 1 : texture.height;
                    Image image = createImage(device, target, convertFormat(texture.format), texture.width, height, texture.depth, texture.levels);
                    textures.emplace(texture.unique_name, image);
                    // cleared to zero, as in ReShade (and the Vulkan layer): what a shader keeps from frame to frame starts
                    // at zero; an image file loaded below replaces it
                    clearTexture(device, image);

                    auto source =
                        std::find_if(texture.annotations.begin(), texture.annotations.end(), [](const auto& a) { return a.name == "source"; });
                    if (source == texture.annotations.end())
                    {
                        continue;
                    }
                    int    channels;
                    GLenum dataFormat;
                    switch (image.format)
                    {
                        case GL_R8:
                            channels   = 1;
                            dataFormat = GL_RED;
                            break;
                        case GL_RG8:
                            channels   = 2;
                            dataFormat = GL_RG;
                            break;
                        case GL_RGBA8:
                            channels   = 4;
                            dataFormat = GL_RGBA;
                            break;
                        default: Logger::err("unsupported format of texture " + texture.name + " for an image file, it stays black"); continue;
                    }
                    const std::vector<uint8_t> data = loadReshadeTextureImage(findReshadeTextureFile(config, effectName, source->value.string_data),
                                                                              source->value.string_data,
                                                                              texture.width,
                                                                              texture.height,
                                                                              channels);
                    gl.ActiveTexture(GL_TEXTURE0);
                    gl.BindTexture(GL_TEXTURE_2D, image.texture);
                    gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
                    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
                    gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
                    gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, texture.width, texture.height, dataFormat, GL_UNSIGNED_BYTE, data.data());
                    if (image.levels > 1)
                    {
                        gl.GenerateMipmap(GL_TEXTURE_2D);
                    }
                    gl.BindTexture(GL_TEXTURE_2D, 0);
                }

                // the image of the chain, for the passes after one that wrote the back buffer
                backBufferCopy = createImage(device, format, width, height);

                // no depth buffer in OpenGL (yet): depth is a black texture, as in ReShade without a depth buffer
                depthPlaceholder       = createImage(device, GL_RGBA8, 1, 1);
                const uint8_t black[4] = {0, 0, 0, 0};
                gl.ActiveTexture(GL_TEXTURE0);
                gl.BindTexture(GL_TEXTURE_2D, depthPlaceholder.texture);
                gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
                gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
                gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, black);
                gl.BindTexture(GL_TEXTURE_2D, 0);

                for (const auto& info : module.samplers)
                {
                    GLuint sampler;
                    gl.GenSamplers(1, &sampler);
                    samplers.push_back(sampler);
                    GLint minFilter, magFilter;
                    convertFilter(info.filter, minFilter, magFilter);
                    gl.SamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, minFilter);
                    gl.SamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, magFilter);
                    gl.SamplerParameteri(sampler, GL_TEXTURE_WRAP_S, convertAddressMode(info.address_u));
                    gl.SamplerParameteri(sampler, GL_TEXTURE_WRAP_T, convertAddressMode(info.address_v));
                    gl.SamplerParameteri(sampler, GL_TEXTURE_WRAP_R, convertAddressMode(info.address_w));
                    gl.SamplerParameterf(sampler, GL_TEXTURE_LOD_BIAS, info.lod_bias);
                    gl.SamplerParameterf(sampler, GL_TEXTURE_MIN_LOD, info.min_lod);
                    gl.SamplerParameterf(sampler, GL_TEXTURE_MAX_LOD, std::min(info.max_lod, 1000.0f));
                }

                gl.GenRenderbuffers(1, &stencil);
                gl.BindRenderbuffer(GL_RENDERBUFFER, stencil);
                gl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width, height);
                gl.BindRenderbuffer(GL_RENDERBUFFER, 0);

                if (module.total_uniform_size)
                {
                    gl.GenBuffers(1, &uniformBuffer);
                }
            }

            GLenum targetFor(const reshadefx::effect::sampler& info)
            {
                auto it = textures.find(info.texture_name);
                return it == textures.end() ? GL_TEXTURE_2D : it->second.target;
            }

            GLuint textureFor(const reshadefx::effect::sampler& info, const Image& color)
            {
                const auto texture = std::find_if(
                    module.textures.begin(), module.textures.end(), [&info](const auto& t) { return t.unique_name == info.texture_name; });
                if (texture != module.textures.end() && texture->semantic == "COLOR")
                {
                    return info.srgb ? color.srgbView : color.texture;
                }
                if (texture != module.textures.end() && texture->semantic == originalSemantic)
                {
                    return info.srgb ? original.srgbView : original.texture;
                }
                if (texture != module.textures.end() && texture->semantic == "DEPTH")
                {
                    // the frame's depth buffer with depthCapture = on, else black as in ReShade without a depth buffer
                    return depthTexture ? depthTexture : depthPlaceholder.texture;
                }
                auto it = textures.find(info.texture_name);
                if (it == textures.end())
                {
                    return depthPlaceholder.texture;
                }
                return info.srgb ? it->second.srgbView : it->second.texture;
            }

            uint32_t                                     width;
            uint32_t                                     height;
            GLenum                                       format;
            reshadefx::effect::effect_module             module;
            size_t                                       technique = 0; // the technique of module that runs
            ReshadePassList                              passList;      // its passes, and those of hidden techniques
            bool                                         setupPending = false; // passes that run once haven't run yet
            std::map<std::string, GLuint>                programCache;
            std::vector<GLuint>                          programs; // per pass
            std::unordered_map<std::string, Image>       textures;
            std::vector<GLuint>                          samplers;
            Image                                        backBufferCopy;
            Image                                        depthPlaceholder;
            GLuint                                       stencil       = 0;
            GLuint                                       depthTexture  = 0; // of this frame
            Image                                        original;          // of this frame
            GLuint                                       uniformBuffer = 0;
            std::vector<uint8_t>                         uniformData;
            std::vector<std::shared_ptr<ReshadeUniform>> uniforms;
        };
    } // namespace

    std::unique_ptr<Effect>
    createReshadeEffect(Device& device, Config* config, const std::string& name, uint32_t width, uint32_t height, GLenum format, bool hudAlpha)
    {
        return std::make_unique<ReshadeEffect>(device, config, name, width, height, format, hudAlpha);
    }
} // namespace vkPost::gl
