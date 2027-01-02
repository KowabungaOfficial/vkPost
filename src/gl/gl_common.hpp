#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "gl_api.hpp"
#include "../settings.hpp"
#include "../upscaling.hpp"

namespace vkPost
{
    class Config;
}

namespace vkPost::gl
{
    // a 2D image of the effect chain: kept top down like Vulkan's (row 0 is the top of the screen)
    struct Image
    {
        GLuint   texture  = 0;
        GLuint   srgbView = 0; // the same texels read and written as sRGB, or texture if the format has no sRGB variant
        GLenum   format   = GL_RGBA8;
        uint32_t width    = 0;
        uint32_t height   = 0;
        uint32_t levels   = 1;
        uint32_t depth    = 1;
        GLenum   target   = GL_TEXTURE_2D; // GL_TEXTURE_1D, GL_TEXTURE_2D or GL_TEXTURE_3D
    };

    // What the effects need from the context: the functions and a few shared objects
    struct Device
    {
        Functions   functions;
        GLuint      depthTexture = 0; // the frame's depth buffer (depthCapture), top down like the images; 0 for none
        Image       original;             // the frame before the effects, while one of them asks for it (usesOriginal)
        bool        es           = false; // an OpenGL ES 3.2 context
        bool        srgbControl  = true;  // GL_FRAMEBUFFER_SRGB can be switched (always on desktop, GL_EXT_sRGB_write_control on ES)
        bool        norm16       = true;  // 16-bit normalized textures (always on desktop, GL_EXT_texture_norm16 on ES)
        bool        imageFormats = true;  // all storage formats (always on desktop, GL_NV_image_formats on ES)
        int         major         = 0;
        int         minor         = 0;
        bool        compatibility = false; // compatibility profile: some legacy state (alpha test) exists
        std::string vendor;
        std::string renderer;
        std::string version;             // GL_VERSION, with the driver's version
        std::vector<GLint> binaryFormats; // the program binary formats of the driver
        std::string programCacheDir;     // where compiled programs are kept (see disk_cache.hpp); empty: not kept
        GLuint      emptyVao      = 0; // full-screen triangles are made from gl_VertexID
        GLuint      linearSampler = 0; // linear, clamp to edge, no mip maps: the sampler of the built-in effects
        GLuint      framebuffer   = 0; // a framebuffer for the effects' passes
        Functions::GetProcAddress getProcAddress = nullptr; // the application's, for libraries that load OpenGL themselves

        Functions& operator*()
        {
            return functions;
        }
        Functions* operator->()
        {
            return &functions;
        }
    };

    // creates an image with immutable storage (and an sRGB view if the format has an sRGB variant)
    Image createImage(Device& device, GLenum format, uint32_t width, uint32_t height, uint32_t levels = 1);
    // a 1D (height and depth 1), 2D or 3D texture
    Image createImage(Device& device, GLenum target, GLenum format, uint32_t width, uint32_t height, uint32_t depth, uint32_t levels);
    void  destroyImage(Device& device, Image& image);

    // compiles and links; the sources get "#version 430" and the defines in front. Throws with the driver's log.
    GLuint createProgram(
        Device& device, const std::string& vertexSource, const std::string& fragmentSource, const std::string& defines, const std::string& name);
    GLuint createComputeProgram(Device& device, const std::string& computeSource, const std::string& defines, const std::string& name);

    // "#define VKPOST_SPEC_<i> <bits>u" for each value, the specialization constants of the built-in shaders
    std::string specDefines(const std::vector<uint32_t>& values);

    // attaches the images (level 0) as color attachments 0.. of device.framebuffer, sets the draw buffers and viewport
    void bindRenderTargets(Device& device, const std::vector<GLuint>& textures, uint32_t width, uint32_t height, GLuint depthStencil = 0);

    // an effect of the chain: reads input, writes output (both of the chain's size and format)
    class Effect
    {
    public:
        virtual ~Effect() = default;

        // called with the device's GL state reset by the runtime: no blending, no tests, all colors written
        virtual void apply(Device& device, const Image& input, const Image& output) = 0;

        // frees the GL objects; the context is current
        virtual void destroy(Device& device) = 0;

        // the number of image units the effect binds (compute shaders), whose bindings the runtime restores
        virtual int imageUnits() const { return 0; }

        // the settings of a ReShade or RetroArch shader, for the settings menu (built-in effects' come from the config)
        virtual const std::vector<Setting>* settings() const { return nullptr; }
        // takes the config's new settings without being built again (RetroArch parameters); false: build it again
        virtual bool updateSettings(Config* /*config*/) { return false; }

        // the texture units the effect binds, whose bindings the runtime restores (it restores 16 anyway)
        virtual int textureUnits() const { return 0; }

        // whether it reads the frame as the game made it, before the effects (Device::original)
        virtual bool usesOriginal() const { return false; }
    };

    // Supersampling: scales the game's picture down into the window's size, with the shader of the Vulkan layer
    class Downscaler
    {
    public:
        // throws if it can't be made
        void create(Device& device, uint32_t gameWidth, uint32_t gameHeight, uint32_t width, uint32_t height, GLenum format, float sharpness);
        void apply(Device& device, const Image& output);
        void destroy(Device& device);

        Image game; // the game's picture is copied into this first
        float sharpness = 0.0f;

        bool fits(uint32_t gameWidth, uint32_t gameHeight, uint32_t width, uint32_t height, GLenum format) const
        {
            return down && game.width == gameWidth && game.height == gameHeight && across.width == width && outputHeight == height && game.format == format;
        }

    private:
        std::unique_ptr<Effect> sideways, down;
        Image                   across; // scaled in one direction, linear light
        uint32_t                outputHeight = 0;
    };

    // Upscaling: the game's picture (with the effects) into the window's size, with the shaders of the Vulkan layer
    class Upscaler
    {
    public:
        // throws if it can't be made. hudMask: the picture's alpha says where the HUD is (temporal)
        void create(Device& device, Config* config, UpscaleMode mode, const ScaledSize& size, GLenum format, float sharpness, bool hudMask = false);
        void apply(Device& device, const Image& input, const Image& output);
        void destroy(Device& device);

        bool fits(UpscaleMode otherMode, const ScaledSize& other, GLenum otherFormat, float otherSharpness, bool otherMask = false) const
        {
            return !passes.empty() && mode == otherMode && size.width == other.width && size.height == other.height && size.shownWidth == other.shownWidth
                   && size.shownHeight == other.shownHeight && format == otherFormat && sharpness == otherSharpness && hudMask == otherMask;
        }

    private:
        std::vector<std::unique_ptr<Effect>> passes;
        Image                                between; // FSR: before its sharpening
        UpscaleMode                          mode = UpscaleMode::Off;
        ScaledSize                           size;
        GLenum                               format    = GL_NONE;
        float                                sharpness = 0.0f;
        bool                                 hudMask   = false;
    };

    // one of the frames that the CRT beam simulator shows for each of the game's (crtbeam.frag.glsl)
    std::unique_ptr<Effect> createBeamEffect(Device& device, uint32_t subframe, uint32_t subframes, float gamma, GLenum format);
    // a ReShade effect, or one of vkPost's own with a name of reshade_common.hpp. hudAlpha: see ReshadeTarget
    std::unique_ptr<Effect>
    createReshadeEffect(Device& device, Config* config, const std::string& name, uint32_t width, uint32_t height, GLenum format, bool hudAlpha = false);

    // sRGB encoding of writes into sRGB images: switched on desktop OpenGL, always on in OpenGL ES (and kept on there)
    void setSrgbWrites(Device& device, bool on);

    // the built-in effects and ReShade shaders by name, like the Vulkan layer; throws if one can't be created
    std::unique_ptr<Effect> createEffect(Device& device, Config* config, const std::string& name, uint32_t width, uint32_t height, GLenum format);
} // namespace vkPost::gl
