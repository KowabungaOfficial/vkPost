// RetroArch shader presets (.slangp) in OpenGL games: librashader's OpenGL filter chain (desktop OpenGL, not OpenGL ES)
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_set>

#include "gl_common.hpp"

#include "config.hpp"
#include "logger.hpp"

// the OpenGL types of librashader.h
#define LIBRA_RUNTIME_OPENGL
#include "retroarch_common.hpp"

namespace vkPost::gl
{
    namespace
    {
        // librashader 0.12 doesn't delete its programs, buffers, vertex array, samplers and LUT textures when a filter
        // chain is freed, so the functions that make and delete those are wrapped: what a chain made and didn't delete
        // is deleted after it's freed, or every rebuild (a reload, a resize, a new preset) would keep them
        enum Kind
        {
            Textures,
            Buffers,
            VertexArrays,
            Samplers,
            Framebuffers,
            Programs,
            KindCount
        };

        using GenFunction       = void (*)(GLsizei n, GLuint* names);
        using CreateWithTarget  = void (*)(GLenum target, GLsizei n, GLuint* names);
        using DeleteFunction    = void (*)(GLsizei n, const GLuint* names);
        using CreateProgramFunc = GLuint (*)();
        using DeleteProgramFunc = void (*)(GLuint program);

        struct RealFunctions
        {
            GenFunction       gen[KindCount]    = {};
            GenFunction       create[KindCount] = {}; // glCreate*: the direct state access ones (textures take a target)
            CreateWithTarget  createTextures    = nullptr;
            DeleteFunction    del[KindCount]    = {};
            CreateProgramFunc createProgram     = nullptr;
            DeleteProgramFunc deleteProgram     = nullptr;
        };

        using Objects = std::unordered_set<GLuint>[KindCount];

        // set while one of a filter chain's functions runs, on the thread with the context current
        struct Calls
        {
            Functions::GetProcAddress getProcAddress = nullptr;
            RealFunctions*            real           = nullptr;
            Objects*                  objects        = nullptr;
        };
        thread_local Calls current;
        // librashader makes its OpenGL calls in the chain functions that are wrapped in a Tracking; if a version calls
        // one elsewhere, the functions of the last chain used on the thread are called (they're the same on Linux)
        thread_local RealFunctions lastReal;

        class Tracking
        {
        public:
            Tracking(Functions::GetProcAddress getProcAddress, RealFunctions* real, Objects* objects) : saved(current)
            {
                current = {getProcAddress, real, objects};
            }
            ~Tracking()
            {
                lastReal = *current.real; // a copy: the chain's own functions go when it does
                current  = saved;
            }
            Tracking(const Tracking&)            = delete;
            Tracking& operator=(const Tracking&) = delete;

        private:
            Calls saved;
        };

        RealFunctions& realFunctions()
        {
            return current.real ? *current.real : lastReal;
        }

        void track(Kind kind, GLsizei n, const GLuint* names)
        {
            if (current.objects && names)
                for (GLsizei i = 0; i < n; i++)
                    if (names[i])
                        (*current.objects)[kind].insert(names[i]);
        }

        void untrack(Kind kind, GLsizei n, const GLuint* names)
        {
            if (current.objects && names)
                for (GLsizei i = 0; i < n; i++)
                    (*current.objects)[kind].erase(names[i]);
        }

        template<Kind kind>
        void genWrapper(GLsizei n, GLuint* names)
        {
            realFunctions().gen[kind](n, names);
            track(kind, n, names);
        }

        template<Kind kind>
        void createWrapper(GLsizei n, GLuint* names)
        {
            realFunctions().create[kind](n, names);
            track(kind, n, names);
        }

        void createTexturesWrapper(GLenum target, GLsizei n, GLuint* names)
        {
            realFunctions().createTextures(target, n, names);
            track(Textures, n, names);
        }

        template<Kind kind>
        void deleteWrapper(GLsizei n, const GLuint* names)
        {
            untrack(kind, n, names);
            realFunctions().del[kind](n, names);
        }

        GLuint createProgramWrapper()
        {
            const GLuint program = realFunctions().createProgram();
            track(Programs, 1, &program);
            return program;
        }

        void deleteProgramWrapper(GLuint program)
        {
            untrack(Programs, 1, &program);
            realFunctions().deleteProgram(program);
        }

        template<typename T>
        const void* wrap(T& real, const void* function, T wrapper)
        {
            real = reinterpret_cast<T>(const_cast<void*>(function));
            return function ? reinterpret_cast<const void*>(wrapper) : nullptr;
        }

        // librashader loads its functions with this while a filter chain is created
        const void* librashaderLoader(const char* name)
        {
            if (!current.getProcAddress)
                return nullptr;
            const void*    function = current.getProcAddress(name);
            RealFunctions& real     = *current.real;
            struct Wrapped
            {
                const char* name;
                Kind        kind;
                bool        create;
            };
            static constexpr Wrapped gens[] = {
                {"glGenTextures", Textures, false},
                {"glGenBuffers", Buffers, false},
                {"glCreateBuffers", Buffers, true},
                {"glGenVertexArrays", VertexArrays, false},
                {"glCreateVertexArrays", VertexArrays, true},
                {"glGenSamplers", Samplers, false},
                {"glCreateSamplers", Samplers, true},
                {"glGenFramebuffers", Framebuffers, false},
                {"glCreateFramebuffers", Framebuffers, true},
            };
            static constexpr GenFunction genWrappers[KindCount] = {
                genWrapper<Textures>, genWrapper<Buffers>, genWrapper<VertexArrays>, genWrapper<Samplers>, genWrapper<Framebuffers>, nullptr};
            static constexpr GenFunction createWrappers[KindCount] = {
                nullptr, createWrapper<Buffers>, createWrapper<VertexArrays>, createWrapper<Samplers>, createWrapper<Framebuffers>, nullptr};
            for (const Wrapped& gen : gens)
            {
                if (std::strcmp(name, gen.name) == 0)
                    return gen.create ? wrap(real.create[gen.kind], function, createWrappers[gen.kind])
                                      : wrap(real.gen[gen.kind], function, genWrappers[gen.kind]);
            }
            static constexpr std::pair<const char*, Kind> deletes[] = {
                {"glDeleteTextures", Textures},
                {"glDeleteBuffers", Buffers},
                {"glDeleteVertexArrays", VertexArrays},
                {"glDeleteSamplers", Samplers},
                {"glDeleteFramebuffers", Framebuffers},
            };
            static constexpr DeleteFunction deleteWrappers[KindCount] = {deleteWrapper<Textures>,
                                                                         deleteWrapper<Buffers>,
                                                                         deleteWrapper<VertexArrays>,
                                                                         deleteWrapper<Samplers>,
                                                                         deleteWrapper<Framebuffers>,
                                                                         nullptr};
            for (const auto& [deleteName, kind] : deletes)
            {
                if (std::strcmp(name, deleteName) == 0)
                    return wrap(real.del[kind], function, deleteWrappers[kind]);
            }
            if (std::strcmp(name, "glCreateTextures") == 0)
                return wrap(real.createTextures, function, createTexturesWrapper);
            if (std::strcmp(name, "glCreateProgram") == 0)
                return wrap(real.createProgram, function, createProgramWrapper);
            if (std::strcmp(name, "glDeleteProgram") == 0)
                return wrap(real.deleteProgram, function, deleteProgramWrapper);
            return function;
        }

        class RetroArchEffect : public Effect
        {
        public:
            RetroArchEffect(Device& device, Config* config, const std::string& effectName, GLenum format) : effectName(effectName)
            {
                // librashader needs desktop OpenGL 3.3 (vkPost needs 4.3 there)
                if (device.es || device.major < 3 || (device.major == 3 && device.minor < 3) || !device.getProcAddress)
                    throw std::runtime_error("RetroArch shaders don't work in OpenGL ES games: librashader needs desktop OpenGL");
                RetroArchPreset preset(config, effectName); // throws with a message for the user
                lib          = preset.lib;
                settingsList = preset.settings;
                if (!lib->gl_filter_chain_create || !lib->gl_filter_chain_frame || !lib->gl_filter_chain_free)
                    throw std::runtime_error(lib->path + " has no OpenGL runtime");

                filter_chain_gl_opt_t options = {};
                options.version               = lib->optionsVersion();
                options.glsl_version          = static_cast<uint16_t>(
                    device.major > 4 || (device.major == 4 && device.minor >= 6) ? 460 : device.major * 100 + device.minor * 10);
                options.use_dsa          = device.major > 4 || (device.major == 4 && device.minor >= 5);
                options.force_no_mipmaps = false;
                options.disable_cache    = false;
                colorSpace               = format == GL_RGBA16F ? LIBRA_COLOR_SPACE_SC_RGB : LIBRA_COLOR_SPACE_SDR;

                auto          create = reinterpret_cast<PFN_libra_gl_filter_chain_create>(lib->gl_filter_chain_create);
                libra_error_t error;
                {
                    Tracking tracking(device.getProcAddress, real.get(), &objects);
                    error = create(&preset.preset, librashaderLoader, &options, &chain);
                }
                getProcAddress = device.getProcAddress;
                if (error)
                {
                    chain = nullptr;
                    deleteLeftovers();
                    throw std::runtime_error("RetroArch shader preset couldn't be built: " + librashaderError(*lib, error));
                }
                preset.preset = nullptr; // the chain has it now
                // the config's parameter values: the preset only takes values for the parameters its file sets, the chain any
                updateSettings(config);
            }

            void apply(Device& /*device*/, const Image& input, const Image& output) override
            {
                frame_gl_opt_t options       = {};
                options.version              = lib->optionsVersion();
                options.frame_direction      = 1;
                options.total_subframes      = 1;
                options.current_subframe     = 1;
                options.frames_per_second    = 60.0f;
                options.color_space          = colorSpace;
                options.brightness_nits      = 200.0f;
                const libra_image_gl_t in    = {input.texture, input.format, input.width, input.height};
                const libra_image_gl_t out   = {output.texture, output.format, output.width, output.height};
                auto                   frame = reinterpret_cast<PFN_libra_gl_filter_chain_frame>(lib->gl_filter_chain_frame);
                libra_error_t          error;
                {
                    Tracking tracking(getProcAddress, real.get(), &objects); // framebuffer textures change with the size
                    error = frame(&chain, frameCount++, in, out, nullptr, nullptr, &options);
                }
                if (error)
                    Logger::err("RetroArch shader " + effectName + ": " + librashaderError(*lib, error));
            }

            void destroy(Device& /*device*/) override
            {
                if (chain)
                {
                    auto     free = reinterpret_cast<PFN_libra_gl_filter_chain_free>(lib->gl_filter_chain_free);
                    Tracking tracking(getProcAddress, real.get(), &objects);
                    free(&chain);
                    chain = nullptr;
                }
                deleteLeftovers();
            }

            // librashader binds textures on the units its shaders say
            int textureUnits() const override
            {
                return 32;
            }

            const std::vector<Setting>* settings() const override
            {
                return &settingsList;
            }

            bool updateSettings(Config* config) override
            {
                if (!chain || !lib->gl_filter_chain_set_param)
                    return false;
                auto setParam = reinterpret_cast<PFN_libra_gl_filter_chain_set_param>(lib->gl_filter_chain_set_param);
                for (const auto& [name, value] : retroarchParameterValues(config, effectName, settingsList, true))
                {
                    if (libra_error_t error = setParam(&chain, name.c_str(), value))
                        Logger::warn("RetroArch shader parameter " + name + ": " + librashaderError(*lib, error));
                }
                return true;
            }

        private:
            void deleteLeftovers()
            {
                size_t count = 0;
                for (int kind = 0; kind < KindCount; kind++)
                {
                    std::vector<GLuint> names(objects[kind].begin(), objects[kind].end());
                    count += names.size();
                    if (names.empty())
                        continue;
                    if (kind == Programs)
                    {
                        if (real->deleteProgram)
                            for (GLuint program : names)
                                real->deleteProgram(program);
                    }
                    else if (real->del[kind])
                        real->del[kind](static_cast<GLsizei>(names.size()), names.data());
                    objects[kind].clear();
                }
                if (count)
                    Logger::debug("deleted " + std::to_string(count) + " OpenGL objects librashader left");
            }

            std::unique_ptr<RealFunctions> real = std::make_unique<RealFunctions>(); // librashader keeps the wrappers
            Objects                        objects;
            Functions::GetProcAddress      getProcAddress = nullptr;
            std::string                    effectName;
            const Librashader*             lib        = nullptr;
            libra_gl_filter_chain_t        chain      = nullptr;
            LIBRA_COLOR_SPACE              colorSpace = LIBRA_COLOR_SPACE_SDR;
            std::vector<Setting>           settingsList;
            size_t                         frameCount = 0;
        };
    } // namespace

    std::unique_ptr<Effect> createRetroArchEffect(Device& device, Config* config, const std::string& name, GLenum format)
    {
        return std::make_unique<RetroArchEffect>(device, config, name, format);
    }
} // namespace vkPost::gl
