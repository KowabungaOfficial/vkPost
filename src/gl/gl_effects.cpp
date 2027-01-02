// The built-in effects for OpenGL, from the same shaders (src/gl/embed_shaders.py) and the same config options
// (effect_params.cpp) as the Vulkan layer

#include <cstring>
#include <algorithm>
#include <cctype>
#include <stdexcept>

#include "disk_cache.hpp"
#include "config_paths.hpp"
#include "gl_common.hpp"
#include <cstdio>
#include <cmath>
#include "gl_shader_sources.hpp"
#include "retroarch_common.hpp"

#include "config.hpp"
#include "effect_params.hpp"
#include "icc_profile.hpp"
#include "logger.hpp"
#include "program_end.hpp"
#include "reshade_common.hpp"

#include "AreaTex.h"
#include "SearchTex.h"
#include "number_text.hpp"

namespace vkPost::gl
{
    std::unique_ptr<Effect> createRetroArchEffect(Device& device, Config* config, const std::string& name, GLenum format);

    Image createImage(Device& device, GLenum format, uint32_t width, uint32_t height, uint32_t levels)
    {
        return createImage(device, GL_TEXTURE_2D, format, width, height, 1, levels);
    }

    Image createImage(Device& device, GLenum target, GLenum format, uint32_t width, uint32_t height, uint32_t depth, uint32_t levels)
    {
        Functions& gl = *device;
        Image      image;
        image.format = format;
        image.width  = width;
        image.height = target == GL_TEXTURE_1D ? 1 : height;
        image.depth  = target == GL_TEXTURE_3D ? depth : 1;
        image.levels = std::max<uint32_t>(levels, 1);
        image.target = target;

        GLint previous = 0;
        gl.GetIntegerv(target == GL_TEXTURE_1D ? GL_TEXTURE_BINDING_1D : target == GL_TEXTURE_3D ? GL_TEXTURE_BINDING_3D : GL_TEXTURE_BINDING_2D, &previous);
        gl.GenTextures(1, &image.texture);
        gl.BindTexture(target, image.texture);
        if (target == GL_TEXTURE_1D)
            gl.TexStorage1D(target, image.levels, format, width);
        else if (target == GL_TEXTURE_3D)
            gl.TexStorage3D(target, image.levels, format, width, height, image.depth);
        else
            gl.TexStorage2D(target, image.levels, format, width, height);

        image.srgbView = image.texture;
        // without texture views (some OpenGL ES drivers) sRGB reads and writes of the image are linear
        if (format == GL_RGBA8 && gl.TextureView)
        {
            gl.GenTextures(1, &image.srgbView);
            gl.TextureView(image.srgbView, target, image.texture, GL_SRGB8_ALPHA8, 0, image.levels, 0, 1);
        }
        gl.BindTexture(target, previous);
        watchForEnd(true);
        return image;
    }

    void destroyImage(Device& device, Image& image)
    {
        if (image.srgbView && image.srgbView != image.texture)
        {
            device->DeleteTextures(1, &image.srgbView);
        }
        if (image.texture)
        {
            device->DeleteTextures(1, &image.texture);
        }
        image = Image();
    }

    namespace
    {
        // OpenGL ES only reads and writes the same image in one shader for the formats r32f, r32i and r32ui: the other image
        // variables need readonly or writeonly, which ReShade's GLSL code doesn't write on its declarations
        // ("layout(binding = 0, rgba8) uniform image2D name;"). A pass that loads an image (imageLoad(name, ...)) and does
        // nothing else with it reads it, one that never loads it writes it (directly or through a function, whose image
        // parameters are writeonly).
        std::string qualifyImagesForEs(const std::string& source, const std::string& name)
        {
            std::string result = source;
            size_t      start  = 0;
            while ((start = result.find("layout(binding = ", start)) != std::string::npos)
            {
                const size_t lineEnd = result.find('\n', start);
                const std::string line = result.substr(start, lineEnd - start);
                const size_t comma = line.find(", ");
                const size_t close = line.find(") uniform ");
                const size_t image = line.find("image", close == std::string::npos ? 0 : close);
                if (comma == std::string::npos || close == std::string::npos || image == std::string::npos || line.back() != ';')
                {
                    start = lineEnd == std::string::npos ? result.size() : lineEnd;
                    continue;
                }
                const std::string format   = line.substr(comma + 2, close - comma - 2);
                const size_t      nameAt   = line.find(' ', image);
                const std::string variable = line.substr(nameAt + 1, line.size() - nameAt - 2);
                if (format == "r32f" || format == "r32i" || format == "r32ui" || variable.empty())
                {
                    start = lineEnd == std::string::npos ? result.size() : lineEnd;
                    continue;
                }
                // count the uses of the variable as a whole word outside of its declaration
                size_t uses = 0, loads = 0;
                auto   isWordChar = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
                for (size_t at = 0; (at = result.find(variable, at)) != std::string::npos; at += variable.size())
                {
                    if (at >= start && at < lineEnd)
                        continue;
                    if ((at > 0 && isWordChar(result[at - 1])) || (at + variable.size() < result.size() && isWordChar(result[at + variable.size()])))
                        continue;
                    uses++;
                    if (at >= 10 && result.compare(at - 10, 10, "imageLoad(") == 0)
                        loads++;
                    else if (at >= 10 && result.compare(at - 10, 10, "imageSize(") == 0)
                        uses--; // imageSize goes with both
                }
                const char* qualifier = loads == 0 ? "writeonly " : loads == uses ? "readonly " : nullptr;
                if (!qualifier)
                {
                    throw std::runtime_error(name + ": OpenGL ES can't read and write the " + format + " storage " + variable
                                             + " in one pass (only r32f, r32i and r32ui storages)");
                }
                result.insert(start + close + 10, qualifier); // "layout(...) uniform writeonly image2D name;"
                start = result.find('\n', start);
                if (start == std::string::npos)
                    break;
            }
            return result;
        }

        GLuint compileShader(Device& device, GLenum type, const std::string& source, const std::string& defines, const std::string& name)
        {
            // a source of ReShade's GLSL code generator starts with its own #version line, which has to come first
            std::string version = "#version 430\n";
            std::string body    = source;
            if (body.rfind("#version", 0) == 0)
            {
                const size_t end = body.find('\n');
                version          = body.substr(0, end + 1);
                body             = body.substr(end + 1);
            }
            // OpenGL ES: GLSL ES 3.20 with precisions for everything that has no default, after the #extension lines (which
            // must come before any code)
            Functions&  gl = *device;
            const bool  es = device.es;
            std::string precision;
            if (es)
            {
                version = "#version 320 es\n";
                // storages in more formats (r16f, rg8 and so on; 16-bit normalized ones with GL_EXT_texture_norm16)
                if (device.imageFormats)
                    version += "#extension GL_NV_image_formats : enable\n";
                size_t start = 0;
                while (body.compare(start, 10, "#extension") == 0)
                {
                    const size_t end = body.find('\n', start);
                    start            = end == std::string::npos ? body.size() : end + 1;
                }
                version += body.substr(0, start);
                body = qualifyImagesForEs(body.substr(start), name);
                precision = "precision highp float;\nprecision highp int;\n";
                for (const char* sampler : {"sampler2D", "sampler3D", "samplerCube", "sampler2DArray", "sampler2DShadow", "isampler2D",
                                            "usampler2D", "isampler3D", "usampler3D", "image2D", "image3D", "iimage2D", "uimage2D",
                                            "iimage3D", "uimage3D"})
                {
                    precision += std::string("precision highp ") + sampler + ";\n";
                }
            }
            const GLchar* sources[] = {version.c_str(), precision.c_str(), defines.c_str(), body.c_str()};

            GLuint shader = gl.CreateShader(type);
            gl.ShaderSource(shader, 4, sources, nullptr);
            // (before it, too: it takes a while, and the last thing may have been the first texture)
            watchForEnd(true);
            gl.CompileShader(shader);
            watchForEnd(true);
            GLint status = 0;
            gl.GetShaderiv(shader, GL_COMPILE_STATUS, &status);
            if (!status)
            {
                GLint length = 0;
                gl.GetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
                std::string log(std::max(length, 1), '\0');
                gl.GetShaderInfoLog(shader, length, nullptr, log.data());
                gl.DeleteShader(shader);
                if (Logger::logLevel() <= LogLevel::Debug)
                {
                    // the lines of the log count from the first source string
                    std::string numbered;
                    int         line = 1;
                    std::string all  = version + precision + defines + body;
                    for (size_t start = 0; start < all.size();)
                    {
                        size_t end = all.find('\n', start);
                        end        = end == std::string::npos ? all.size() : end;
                        numbered += std::to_string(line++) + ": " + all.substr(start, end - start) + "\n";
                        start = end + 1;
                    }
                    Logger::debug("source of " + name + ":\n" + numbered);
                }
                throw std::runtime_error(name + ": the "
                                         + (type == GL_VERTEX_SHADER     ? "vertex"
                                            : type == GL_COMPUTE_SHADER ? "compute"
                                                                        : "fragment")
                                         + " shader failed to compile:\n" + log.c_str());
            }
            return shader;
        }
    } // namespace

    namespace
    {
        constexpr uint32_t programCacheMagic = 0x4750'4B56; // "VKPG"

        // a program from the cache, 0 if it isn't there or the driver doesn't take it (e.g. after a driver update)
        GLuint loadCachedProgram(Device& device, const std::string& path)
        {
            auto data = readCacheFile(path, 64u << 20);
            if (!data || data->size() <= 8)
                return 0;
            uint32_t magic  = 0;
            GLint    format = 0;
            std::memcpy(&magic, data->data(), 4);
            std::memcpy(&format, data->data() + 4, 4);
            // a format the driver doesn't have would be a GL error
            if (magic != programCacheMagic || std::find(device.binaryFormats.begin(), device.binaryFormats.end(), format) == device.binaryFormats.end())
                return 0;
            Functions& gl      = *device;
            GLuint     program = gl.CreateProgram();
            gl.ProgramBinary(program, static_cast<GLenum>(format), data->data() + 8, static_cast<GLsizei>(data->size() - 8));
            GLint status = 0;
            gl.GetProgramiv(program, GL_LINK_STATUS, &status);
            if (!status)
            {
                gl.DeleteProgram(program);
                return 0;
            }
            return program;
        }

        void saveProgram(Device& device, GLuint program, const std::string& path)
        {
            Functions& gl     = *device;
            GLint      length = 0;
            gl.GetProgramiv(program, GL_PROGRAM_BINARY_LENGTH, &length);
            if (length <= 0)
                return;
            std::vector<uint8_t> data(8 + static_cast<size_t>(length));
            GLsizei              written = 0;
            GLenum               format  = 0;
            gl.GetProgramBinary(program, length, &written, &format, data.data() + 8);
            if (written <= 0)
                return;
            std::memcpy(data.data(), &programCacheMagic, 4);
            std::memcpy(data.data() + 4, &format, 4);
            writeCacheFile(path, data.data(), 8 + static_cast<size_t>(written));
        }
    } // namespace

    GLuint createProgram(
        Device& device, const std::string& vertexSource, const std::string& fragmentSource, const std::string& defines, const std::string& name)
    {
        Functions& gl = *device;
        // compiled programs are kept per driver: the key is everything that goes into them
        std::string cachePath;
        if (!device.programCacheDir.empty())
        {
            cachePath = device.programCacheDir + "/"
                        + hashHex(device.vendor + "\n" + device.renderer + "\n" + device.version + "\n" VKPOST_VERSION "\n" + defines + "\n\x01"
                                  + vertexSource + "\n\x02" + fragmentSource)
                        + ".bin";
            if (GLuint program = loadCachedProgram(device, cachePath))
                return program;
        }

        GLuint vertexShader = compileShader(device, GL_VERTEX_SHADER, vertexSource, defines, name);
        GLuint     fragmentShader = 0;
        try
        {
            fragmentShader = compileShader(device, GL_FRAGMENT_SHADER, fragmentSource, defines, name);
        }
        catch (...)
        {
            gl.DeleteShader(vertexShader);
            throw;
        }

        GLuint program = gl.CreateProgram();
        if (!cachePath.empty())
            gl.ProgramParameteri(program, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
        gl.AttachShader(program, vertexShader);
        gl.AttachShader(program, fragmentShader);
        gl.LinkProgram(program);
        watchForEnd(true);
        gl.DetachShader(program, vertexShader);
        gl.DetachShader(program, fragmentShader);
        gl.DeleteShader(vertexShader);
        gl.DeleteShader(fragmentShader);

        GLint status = 0;
        gl.GetProgramiv(program, GL_LINK_STATUS, &status);
        if (!status)
        {
            GLint length = 0;
            gl.GetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
            std::string log(std::max(length, 1), '\0');
            gl.GetProgramInfoLog(program, length, nullptr, log.data());
            gl.DeleteProgram(program);
            throw std::runtime_error(name + ": the shaders failed to link:\n" + log.c_str());
        }
        if (!cachePath.empty())
            saveProgram(device, program, cachePath);
        return program;
    }

    GLuint createComputeProgram(Device& device, const std::string& computeSource, const std::string& defines, const std::string& name)
    {
        Functions&  gl = *device;
        std::string cachePath;
        if (!device.programCacheDir.empty())
        {
            cachePath = device.programCacheDir + "/"
                        + hashHex(device.vendor + "\n" + device.renderer + "\n" + device.version + "\n" VKPOST_VERSION "\n" + defines + "\n\x03"
                                  + computeSource)
                        + ".bin";
            if (GLuint program = loadCachedProgram(device, cachePath))
                return program;
        }
        GLuint shader  = compileShader(device, GL_COMPUTE_SHADER, computeSource, defines, name);
        GLuint program = gl.CreateProgram();
        if (!cachePath.empty())
            gl.ProgramParameteri(program, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
        gl.AttachShader(program, shader);
        gl.LinkProgram(program);
        watchForEnd(true);
        gl.DetachShader(program, shader);
        gl.DeleteShader(shader);
        GLint status = 0;
        gl.GetProgramiv(program, GL_LINK_STATUS, &status);
        if (!status)
        {
            GLint length = 0;
            gl.GetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
            std::string log(std::max(length, 1), '\0');
            gl.GetProgramInfoLog(program, length, nullptr, log.data());
            gl.DeleteProgram(program);
            throw std::runtime_error(name + ": the compute shader failed to link:\n" + log.c_str());
        }
        if (!cachePath.empty())
            saveProgram(device, program, cachePath);
        return program;
    }

    void setSrgbWrites(Device& device, bool on)
    {
        if (device.es)
            return;
        if (on)
            device->Enable(GL_FRAMEBUFFER_SRGB);
        else
            device->Disable(GL_FRAMEBUFFER_SRGB);
    }

    std::string specDefines(const std::vector<uint32_t>& values)
    {
        std::string defines;
        for (size_t i = 0; i < values.size(); i++)
        {
            defines += "#define VKPOST_SPEC_" + std::to_string(i) + " " + std::to_string(values[i]) + "u\n";
            // the same bits as a float literal (exact with 9 digits), for the float constants
            float value;
            std::memcpy(&value, &values[i], sizeof(value));
            const std::string literal = std::isfinite(value) ? numberText(value, 9, std::ios_base::scientific) : "uintBitsToFloat(" + std::to_string(values[i]) + "u)";
            defines += "#define VKPOST_SPECF_" + std::to_string(i) + " " + literal + "\n";
        }
        return defines;
    }

    void bindRenderTargets(Device& device, const std::vector<GLuint>& textures, uint32_t width, uint32_t height, GLuint depthStencil)
    {
        Functions& gl = *device;
        gl.BindFramebuffer(GL_FRAMEBUFFER, device.framebuffer);
        GLenum drawBuffers[8];
        for (GLuint i = 0; i < 8; i++)
        {
            gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, i < textures.size() ? textures[i] : 0, 0);
            drawBuffers[i] = GL_COLOR_ATTACHMENT0 + i;
        }
        gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depthStencil);
        gl.DrawBuffers(static_cast<GLsizei>(std::min<size_t>(textures.size(), 8)), drawBuffers);
        gl.Viewport(0, 0, width, height);
    }

    namespace
    {
        void bindTexture(Functions& gl, GLuint unit, GLenum target, GLuint texture, GLuint sampler)
        {
            gl.ActiveTexture(GL_TEXTURE0 + unit);
            gl.BindTexture(target, texture);
            gl.BindSampler(unit, sampler);
        }

        void drawFullScreenTriangle(Device& device)
        {
            device->BindVertexArray(device.emptyVao);
            device->DrawArrays(GL_TRIANGLES, 0, 3);
            watchForEnd(true);
        }

        // a single pass over the image: cas, rcas, dls, fxaa, deband, color, vignette, lut and grain
        class SimpleEffect : public Effect
        {
        public:
            SimpleEffect(Device& device, const char* name, const char* fragmentSource, const SpecConstants& constants, bool srgb) : srgb(srgb)
            {
                program = createProgram(device, shaders::full_screen_triangle_vert, fragmentSource, specDefines(constants.values), name);
            }

            void apply(Device& device, const Image& input, const Image& output) override
            {
                Functions& gl = *device;
                gl.UseProgram(program);
                bindTexture(gl, 0, GL_TEXTURE_2D, srgb ? input.srgbView : input.texture, device.linearSampler);
                bindExtraTextures(device);
                bindRenderTargets(device, {srgb ? output.srgbView : output.texture}, output.width, output.height);
                if (srgb)
                    setSrgbWrites(device, true);
                drawFullScreenTriangle(device);
                if (srgb)
                    setSrgbWrites(device, false);
            }

            void destroy(Device& device) override
            {
                device->DeleteProgram(program);
                program = 0;
            }

        protected:
            virtual void bindExtraTextures(Device&)
            {
            }

            GLuint program = 0;
            bool   srgb    = false;
        };

        // the frame count in the uniform buffer of binding 8 (set 1, binding 0 of the shader), new for every frame
        class GrainEffect : public SimpleEffect
        {
        public:
            GrainEffect(Device& device, const SpecConstants& constants) : SimpleEffect(device, "grain", shaders::grain_frag, constants, false)
            {
                device->GenBuffers(1, &frameBuffer);
            }

            void destroy(Device& device) override
            {
                device->DeleteBuffers(1, &frameBuffer);
                frameBuffer = 0;
                SimpleEffect::destroy(device);
            }

        protected:
            void bindExtraTextures(Device& device) override
            {
                Functions& gl = *device;
                frameCount++;
                const uint32_t data[4] = {frameCount, 0, 0, 0};
                gl.BindBuffer(GL_UNIFORM_BUFFER, frameBuffer);
                // a new store every frame, so that the driver doesn't wait for the last frame's draw
                gl.BufferData(GL_UNIFORM_BUFFER, sizeof(data), data, GL_STREAM_DRAW);
                gl.BindBufferBase(GL_UNIFORM_BUFFER, 8, frameBuffer);
            }

            GLuint   frameBuffer = 0;
            uint32_t frameCount  = 0;
        };

        class LutEffect : public SimpleEffect
        {
        public:
            LutEffect(Device& device, const LutData& lut, bool hdr, int bits)
                : SimpleEffect(device, "lut", shaders::lut_frag, lut.constants(hdr, bits), false)
            {
                Functions& gl = *device;
                gl.GenTextures(1, &lutTexture);
                gl.BindTexture(GL_TEXTURE_3D, lutTexture);
                gl.TexStorage3D(GL_TEXTURE_3D, 1, GL_RGBA16F, lut.size, lut.size, lut.size);
                gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
                gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
                gl.TexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, lut.size, lut.size, lut.size, GL_RGBA, GL_HALF_FLOAT, lut.rgba.data());
                gl.BindTexture(GL_TEXTURE_3D, 0);
            }

            void destroy(Device& device) override
            {
                device->DeleteTextures(1, &lutTexture);
                SimpleEffect::destroy(device);
            }

        protected:
            void bindExtraTextures(Device& device) override
            {
                // layout(set = 1, binding = 0) in the shader, binding 8 in OpenGL
                bindTexture(*device, 8, GL_TEXTURE_3D, lutTexture, device.linearSampler);
            }

            GLuint lutTexture = 0;
        };

        // NVIDIA Image Scaling's upscaler: its filter banks in a texture (set 1, binding 0 in the shader: 8 here)
        class NisScaleEffect : public SimpleEffect
        {
        public:
            NisScaleEffect(Device& device, const SpecConstants& constants) : SimpleEffect(device, "nis upscaling", shaders::nisscale_frag, constants, false)
            {
                Functions&               gl     = *device;
                const std::vector<float> texels = nisFilters();
                gl.GenTextures(1, &filters);
                gl.BindTexture(GL_TEXTURE_2D, filters);
                gl.TexStorage2D(GL_TEXTURE_2D, 1, GL_R32F, nisFilterWidth, nisFilterHeight);
                gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); // (floats can't be read smoothly in OpenGL ES)
                gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
                gl.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
                gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
                gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, nisFilterWidth, nisFilterHeight, GL_RED, GL_FLOAT, texels.data());
                gl.BindTexture(GL_TEXTURE_2D, 0);
            }

            void destroy(Device& device) override
            {
                device->DeleteTextures(1, &filters);
                filters = 0;
                SimpleEffect::destroy(device);
            }

        protected:
            void bindExtraTextures(Device& device) override
            {
                bindTexture(*device, 8, GL_TEXTURE_2D, filters, 0);
            }

            GLuint filters = 0;
        };

        // SMAA 1x: edge detection, blending weights, neighborhood blending, like the Vulkan layer
        class SmaaEffect : public Effect
        {
        public:
            SmaaEffect(Device& device, Config* config, uint32_t width, uint32_t height, bool hdr)
            {
                // depth edge detection needs depthCapture = on, else it falls back to luma
                const SmaaSettings settings = smaaSettings(config, width, height, config->getOption<bool>("depthCapture", false), hdr);
                const std::string  defines  = specDefines(settings.constants.values);
                depthEdges                  = settings.edgeDetection == 2;
                const char*        edgeFrag = settings.edgeDetection == 1 ? shaders::smaa_edge_color_frag
                                              : depthEdges                ? shaders::smaa_edge_depth_frag
                                                                          : shaders::smaa_edge_luma_frag;

                try
                {
                    edgeProgram  = createProgram(device, shaders::smaa_edge_vert, edgeFrag, defines, "smaa edge detection");
                    blendProgram = createProgram(device, shaders::smaa_blend_vert, shaders::smaa_blend_frag, defines, "smaa blending weights");
                    neighborProgram =
                        createProgram(device, shaders::smaa_neighbor_vert, shaders::smaa_neighbor_frag, defines, "smaa neighborhood blending");
                }
                catch (...)
                {
                    destroy(device);
                    throw;
                }

                edges   = createImage(device, GL_RGBA8, width, height);
                weights = createImage(device, GL_RGBA8, width, height);

                Functions& gl = *device;
                gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
                gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
                gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
                gl.GenTextures(1, &areaTexture);
                gl.BindTexture(GL_TEXTURE_2D, areaTexture);
                gl.TexStorage2D(GL_TEXTURE_2D, 1, GL_RG8, AREATEX_WIDTH, AREATEX_HEIGHT);
                gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, AREATEX_WIDTH, AREATEX_HEIGHT, GL_RG, GL_UNSIGNED_BYTE, areaTexBytes);
                gl.GenTextures(1, &searchTexture);
                gl.BindTexture(GL_TEXTURE_2D, searchTexture);
                gl.TexStorage2D(GL_TEXTURE_2D, 1, GL_R8, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT);
                gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, GL_RED, GL_UNSIGNED_BYTE, searchTexBytes);
                gl.BindTexture(GL_TEXTURE_2D, 0);
            }

            void apply(Device& device, const Image& input, const Image& output) override
            {
                Functions&    gl           = *device;
                const GLfloat clearColor[] = {0.0f, 0.0f, 0.0f, 1.0f};

                // the bindings are those of the Vulkan shaders: 0 color, 1 edges, 2 area, 3 search, 4 weights
                gl.UseProgram(edgeProgram);
                bindTexture(gl, 0, GL_TEXTURE_2D, input.texture, device.linearSampler);
                if (depthEdges)
                {
                    // the depth of the frame at binding 5; without one this frame (none found) the edges come from nothing
                    bindTexture(gl, 5, GL_TEXTURE_2D, device.depthTexture, device.linearSampler);
                }
                bindRenderTargets(device, {edges.texture}, edges.width, edges.height);
                gl.ClearBufferfv(GL_COLOR, 0, clearColor);
                drawFullScreenTriangle(device);

                gl.UseProgram(blendProgram);
                bindTexture(gl, 1, GL_TEXTURE_2D, edges.texture, device.linearSampler);
                bindTexture(gl, 2, GL_TEXTURE_2D, areaTexture, device.linearSampler);
                bindTexture(gl, 3, GL_TEXTURE_2D, searchTexture, device.linearSampler);
                bindRenderTargets(device, {weights.texture}, weights.width, weights.height);
                gl.ClearBufferfv(GL_COLOR, 0, clearColor);
                drawFullScreenTriangle(device);

                gl.UseProgram(neighborProgram);
                bindTexture(gl, 0, GL_TEXTURE_2D, input.texture, device.linearSampler);
                bindTexture(gl, 4, GL_TEXTURE_2D, weights.texture, device.linearSampler);
                bindRenderTargets(device, {output.texture}, output.width, output.height);
                drawFullScreenTriangle(device);
            }

            void destroy(Device& device) override
            {
                Functions& gl = *device;
                for (GLuint* program : {&edgeProgram, &blendProgram, &neighborProgram})
                {
                    if (*program)
                        gl.DeleteProgram(*program);
                    *program = 0;
                }
                for (GLuint* texture : {&areaTexture, &searchTexture})
                {
                    if (*texture)
                        gl.DeleteTextures(1, texture);
                    *texture = 0;
                }
                destroyImage(device, edges);
                destroyImage(device, weights);
            }

        private:
            bool   depthEdges      = false;
            GLuint edgeProgram     = 0;
            GLuint blendProgram    = 0;
            GLuint neighborProgram = 0;
            GLuint areaTexture     = 0;
            GLuint searchTexture   = 0;
            Image  edges;
            Image  weights;
        };
    } // namespace

    void Downscaler::create(Device& device, uint32_t gameWidth, uint32_t gameHeight, uint32_t width, uint32_t height, GLenum format, float sharp)
    {
        destroy(device);
        sharpness = sharp;
        const auto pass = [&](bool second) {
            SpecConstants constants;
            constants.addBool(second);
            constants.addFloat(float(second ? gameHeight : gameWidth));
            constants.addFloat(float(second ? height : width));
            constants.addFloat(std::clamp(sharp, 0.0f, 1.0f));
            constants.addInt(format == GL_RGBA16F ? 1 : 0); // scRGB
            return std::make_unique<SimpleEffect>(device, "supersampling", shaders::supersample_frag, constants, false);
        };
        sideways     = pass(false);
        down         = pass(true);
        game         = createImage(device, format, gameWidth, gameHeight);
        across       = createImage(device, GL_RGBA16F, width, gameHeight);
        outputHeight = height;
    }

    void Downscaler::apply(Device& device, const Image& output)
    {
        sideways->apply(device, game, across);
        down->apply(device, across, output);
    }

    void Downscaler::destroy(Device& device)
    {
        for (auto* pass : {&sideways, &down})
        {
            if (*pass)
                (*pass)->destroy(device);
            pass->reset();
        }
        destroyImage(device, game);
        destroyImage(device, across);
        outputHeight = 0;
    }

    void Upscaler::create(Device& device, Config* config, UpscaleMode newMode, const ScaledSize& newSize, GLenum newFormat, float newSharpness, bool newMask)
    {
        destroy(device);
        const int  encoding = newFormat == GL_RGBA16F ? 1 : 0; // scRGB
        const auto simple   = [&](const char* name, const char* shader, const SpecConstants& constants) {
            passes.push_back(std::make_unique<SimpleEffect>(device, name, shader, constants, false));
        };
        switch (newMode)
        {
            case UpscaleMode::Fsr:
                simple("fsr upscaling", shaders::easu_frag, easuConstants(newSize));
                if (newSharpness > 0.0f)
                {
                    simple("fsr sharpening", shaders::rcas_frag, easuSharpenConstants(newSharpness, encoding));
                    between = createImage(device, newFormat, newSize.shownWidth, newSize.shownHeight);
                }
                break;
            case UpscaleMode::Nis: passes.push_back(std::make_unique<NisScaleEffect>(device, nisScaleConstants(newSharpness, encoding, newSize))); break;
            case UpscaleMode::Temporal:
                passes.push_back(createReshadeEffect(device,
                                                     config,
                                                     temporalUpscaleEffectName(newSize.width, newSize.height, int(std::lround(newSharpness * 100.0f)), newMask),
                                                     newSize.shownWidth,
                                                     newSize.shownHeight,
                                                     newFormat));
                break;
            default: simple("upscaling", shaders::upscale_frag, plainUpscaleConstants(newMode, newSize)); break;
        }
        mode      = newMode;
        size      = newSize;
        format    = newFormat;
        sharpness = newSharpness;
        hudMask   = newMask;
    }

    void Upscaler::apply(Device& device, const Image& input, const Image& output)
    {
        if (passes.size() == 2)
        {
            passes[0]->apply(device, input, between);
            passes[1]->apply(device, between, output);
        }
        else if (!passes.empty())
        {
            passes[0]->apply(device, input, output);
        }
    }

    void Upscaler::destroy(Device& device)
    {
        for (auto& pass : passes)
            pass->destroy(device);
        passes.clear();
        destroyImage(device, between);
    }

    std::unique_ptr<Effect> createBeamEffect(Device& device, uint32_t subframe, uint32_t subframes, float gamma, GLenum format)
    {
        SpecConstants constants;
        constants.addInt(int32_t(subframe));
        constants.addInt(int32_t(subframes));
        constants.addFloat(gamma);
        constants.addInt(format == GL_RGBA16F ? 1 : 0); // scRGB
        constants.addBool(false);
        return std::make_unique<SimpleEffect>(device, "crt beam", shaders::crtbeam_frag, constants, false);
    }

    std::unique_ptr<Effect>
    createEffect(Device& device, Config* config, const std::string& effectName, uint32_t width, uint32_t height, GLenum format)
    {
        const bool        hdr  = format == GL_RGBA16F;
        const int         bits = (hdr || format == GL_RGB10_A2) ? 10 : 8;
        const std::string name = builtinEffectName(config, effectName);
        if (name == "cas")
            return std::make_unique<SimpleEffect>(device, "cas", shaders::cas_frag, casConstants(config, hdr), false);
        if (name == "dls")
            return std::make_unique<SimpleEffect>(device, "dls", shaders::dls_frag, dlsConstants(config, hdr), false);
        if (name == "fxaa")
            return std::make_unique<SimpleEffect>(device, "fxaa", shaders::fxaa_frag, fxaaConstants(config, width, height, hdr), true);
        if (name == "deband")
            return std::make_unique<SimpleEffect>(device, "deband", shaders::deband_frag, debandConstants(config, width, height, hdr, bits), false);
        if (name == "color")
            return std::make_unique<SimpleEffect>(device, "color", shaders::color_frag, colorConstants(config, hdr), false);
        if (name == "rcas")
            return std::make_unique<SimpleEffect>(device, "rcas", shaders::rcas_frag, rcasConstants(config, hdr), false);
        if (name == "vignette")
            return std::make_unique<SimpleEffect>(device, "vignette", shaders::vignette_frag, vignetteConstants(config, width, height, hdr ? 1 : 0), false);
        if (name == "grain")
            return std::make_unique<GrainEffect>(device, grainConstants(config, hdr));
        if (name == "autohdr")
            throw std::runtime_error("Auto HDR is for Vulkan games (native, or DirectX through DXVK and VKD3D-Proton): OpenGL games can't "
                                     "show HDR here");
        if (name == "nis")
            return std::make_unique<SimpleEffect>(device, "nis", shaders::nis_frag, nisConstants(config, hdr ? 1 : 0), false);
        if (name == "colorblind")
            return std::make_unique<SimpleEffect>(device, "colorblind", shaders::colorblind_frag, colorblindConstants(config, hdr ? 1 : 0), false);
        if (name == "hdrtonemap")
            return std::make_unique<SimpleEffect>(device, "hdrtonemap", shaders::hdrtonemap_frag, hdrToneMapConstants(config, hdr ? 1 : 0), false);
        if (name == "lut")
            return std::make_unique<LutEffect>(device, loadLut(config), hdr, bits);
        if (name == "screenprofile")
        {
            const std::string file = screenProfileFile(config, "");
            if (file.empty())
                throw std::runtime_error("screenprofile needs screenProfile = /path/to/profile.icc (or a .cube) in the config");
            if (hdr)
                throw std::runtime_error("the picture is HDR, a screen profile is for SDR");
            return std::make_unique<LutEffect>(device, loadScreenProfile(config, file), hdr, bits);
        }
        if (name == "smaa")
            return std::make_unique<SmaaEffect>(device, config, width, height, hdr);
        if (isRetroArchEffect(config, effectName))
            return createRetroArchEffect(device, config, effectName, format);
        // (hud writes where it is into the alpha channel: the runtime keeps that out of the window)
        return createReshadeEffect(device, config, effectName, width, height, format, name == "hud");
    }
} // namespace vkPost::gl
