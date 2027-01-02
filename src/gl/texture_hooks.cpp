#include "texture_hooks.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>

#include "gl_runtime.hpp"
#include "real_function.hpp"
#include "texture_settings.hpp"

using vkPost::gl::Hook;
using vkPost::gl::RealFunction;
using vkPost::gl::GLX;

namespace
{
    // (numbers of their own: the games' headers and vkPost's may have them or not)
    constexpr unsigned minFilter = 0x2801, maxAnisotropy = 0x84FE, lodBias = 0x8501;
    constexpr unsigned linearMipmapNearest = 0x2701, linearMipmapLinear = 0x2703;
    constexpr unsigned version = 0x1F02, extensions = 0x1F03, numberOfExtensions = 0x821D, largestAnisotropy = 0x84FF;

    template<typename Function>
    Function as(void* function)
    {
        return reinterpret_cast<Function>(function);
    }

    // a function of OpenGL itself, for the current context
    void* find(const char* name, RealFunction& function)
    {
        if (void* found = function.get())
            return found;
        static RealFunction glx{"glXGetProcAddressARB", GLX}, egl{"eglGetProcAddress", vkPost::gl::EGL};
        for (RealFunction* getter : {&glx, &egl})
            if (auto get = as<void* (*) (const char*)>(getter->get()))
                if (void* found = get(name))
                {
                    function.offer(found);
                    return found;
                }
        return nullptr;
    }

    // what the current context can do
    struct Context
    {
        void* context    = nullptr;
        bool  bias       = false; // OpenGL ES has none
        float anisotropy = 0.0f;  // the largest one, 0: it has none
    };
    const Context& current()
    {
        static thread_local Context known;
        static RealFunction         glx{"glXGetCurrentContext", GLX}, egl{"eglGetCurrentContext", vkPost::gl::EGL};
        void*                       context = nullptr;
        for (RealFunction* getter : {&glx, &egl})
            if (auto get = as<void* (*) ()>(getter->get()); get && !context)
                context = get();
        if (!context || context == known.context)
            return known;
        known         = Context();
        known.context = context;
        static RealFunction getString{"glGetString", GLX}, getStringi{"glGetStringi", GLX}, getIntegerv{"glGetIntegerv", GLX}, getFloatv{"glGetFloatv", GLX};
        const auto          string = as<const unsigned char* (*) (unsigned)>(find("glGetString", getString));
        const auto          text   = string ? reinterpret_cast<const char*>(string(version)) : nullptr;
        if (!text)
            return known;
        const bool es    = std::strstr(text, "OpenGL ES") != nullptr;
        const int  major = std::atoi(text + std::strcspn(text, "0123456789"));
        const char* dot  = std::strchr(text, '.');
        const int  minor = dot ? std::atoi(dot + 1) : 0;
        known.bias       = !es;
        bool found       = !es && (major > 4 || (major == 4 && minor >= 6));
        if (!found && major >= 3)
        {
            const auto integer = as<void (*)(unsigned, int*)>(find("glGetIntegerv", getIntegerv));
            const auto indexed = as<const unsigned char* (*) (unsigned, unsigned)>(find("glGetStringi", getStringi));
            int        count   = 0;
            if (integer && indexed)
                integer(numberOfExtensions, &count);
            for (int i = 0; i < count && !found; i++)
            {
                const auto name = reinterpret_cast<const char*>(indexed(extensions, unsigned(i)));
                found           = name && std::strcmp(name, "GL_EXT_texture_filter_anisotropic") == 0;
            }
        }
        else if (!found)
        {
            const auto all = reinterpret_cast<const char*>(string(extensions));
            found          = all && std::strstr(all, "GL_EXT_texture_filter_anisotropic") != nullptr;
        }
        const auto number = as<void (*)(unsigned, float*)>(find("glGetFloatv", getFloatv));
        if (found && number)
            number(largestAnisotropy, &known.anisotropy);
        return known;
    }

    float number(float value)
    {
        return value;
    }
    float number(int value)
    {
        return float(value);
    }
    template<typename Value>
    float number(const Value* value)
    {
        return value ? float(*value) : 0.0f;
    }

    const vkPost::TextureSettings& settings()
    {
        static const vkPost::TextureSettings known = vkPost::gl::textureSettingsAtStart();
        return known;
    }

    // A game with its own numbers for these may set them before the filter, and they aren't replaced then: it's asked what is
    // there. Not for other games, many of them set the filter again and again while they draw.
    std::atomic<bool> ownBias{false}, ownAnisotropy{false};

    // The game sets one parameter of a texture or a sampler object. game(): as the game wants it, set(): another number, get():
    // the number that is there
    template<typename Game, typename Set, typename Get>
    void parameter(unsigned name, float value, const Game& game, const Set& set, const Get& get)
    {
        if (!settings().on() || (name != minFilter && name != maxAnisotropy && name != lodBias))
            return game();
        const Context& context    = current();
        const float    anisotropy = std::min(settings().anisotropy, context.anisotropy);
        const float    bias       = context.bias ? settings().lodBias : 0.0f;
        if (name == lodBias && bias != 0.0f)
        {
            if (value != 0.0f)
                ownBias.store(true, std::memory_order_relaxed);
            return set(lodBias, value + bias);
        }
        if (name == maxAnisotropy && anisotropy > 1.0f)
        {
            if (value > anisotropy)
                ownAnisotropy.store(true, std::memory_order_relaxed);
            return value >= anisotropy ? game() : set(maxAnisotropy, anisotropy);
        }
        game();
        // textures with mipmaps, and not those of pixel art
        if (name != minFilter || (unsigned(value) != linearMipmapNearest && unsigned(value) != linearMipmapLinear))
            return;
        if (anisotropy > 1.0f && (!ownAnisotropy.load(std::memory_order_relaxed) || get(maxAnisotropy) < anisotropy))
            set(maxAnisotropy, anisotropy);
        if (bias != 0.0f && (!ownBias.load(std::memory_order_relaxed) || get(lodBias) == 0.0f))
            set(lodBias, bias);
    }
} // namespace

// X(function, the same with a float, the one that reads it, what it takes before the value, these, the value's type)
#define VKPOST_TEXTURE_VALUES(X, name, getter, parameters, arguments) \
    X(name##f, name##f, getter, parameters, arguments, float) \
    X(name##i, name##f, getter, parameters, arguments, int) \
    X(name##fv, name##f, getter, parameters, arguments, const float*) \
    X(name##iv, name##f, getter, parameters, arguments, const int*)
#define VKPOST_TEXTURE_INTEGERS(X, name, getter, parameters, arguments) \
    X(name##Iiv, name##f, getter, parameters, arguments, const int*) \
    X(name##Iuiv, name##f, getter, parameters, arguments, const unsigned*)
#define VKPOST_COMMA ,
#define VKPOST_TEXTURE_PARAMETERS(X) \
    VKPOST_TEXTURE_VALUES(X, glTexParameter, glGetTexParameterfv, unsigned object, object) \
    VKPOST_TEXTURE_INTEGERS(X, glTexParameter, glGetTexParameterfv, unsigned object, object) \
    VKPOST_TEXTURE_VALUES(X, glSamplerParameter, glGetSamplerParameterfv, unsigned object, object) \
    VKPOST_TEXTURE_INTEGERS(X, glSamplerParameter, glGetSamplerParameterfv, unsigned object, object) \
    VKPOST_TEXTURE_VALUES(X, glTextureParameter, glGetTextureParameterfv, unsigned object, object) \
    VKPOST_TEXTURE_INTEGERS(X, glTextureParameter, glGetTextureParameterfv, unsigned object, object) \
    X(glTextureParameterfEXT, glTextureParameterfEXT, glGetTextureParameterfvEXT, unsigned object VKPOST_COMMA unsigned target, object VKPOST_COMMA target, float) \
    X(glTextureParameteriEXT, glTextureParameterfEXT, glGetTextureParameterfvEXT, unsigned object VKPOST_COMMA unsigned target, object VKPOST_COMMA target, int) \
    X(glTextureParameterfvEXT, glTextureParameterfEXT, glGetTextureParameterfvEXT, unsigned object VKPOST_COMMA unsigned target, object VKPOST_COMMA target, const float*) \
    X(glTextureParameterivEXT, glTextureParameterfEXT, glGetTextureParameterfvEXT, unsigned object VKPOST_COMMA unsigned target, object VKPOST_COMMA target, const int*)

namespace
{
#define VKPOST_TEXTURE_REAL(name, withFloat, getter, parameters, arguments, type) RealFunction real_##name{#name, GLX};
    VKPOST_TEXTURE_PARAMETERS(VKPOST_TEXTURE_REAL)
    RealFunction real_glGetTexParameterfv{"glGetTexParameterfv", GLX}, real_glGetSamplerParameterfv{"glGetSamplerParameterfv", GLX},
        real_glGetTextureParameterfv{"glGetTextureParameterfv", GLX}, real_glGetTextureParameterfvEXT{"glGetTextureParameterfvEXT", GLX};
} // namespace

#define VKPOST_TEXTURE_HOOK(name, withFloat, getter, parameters, arguments, type) \
    VKPOST_EXPORT void name(parameters, unsigned parameterName, type value) \
    { \
        const auto real = as<void (*)(parameters, unsigned, type)>(find(#name, real_##name)); \
        if (!real) \
            return; \
        parameter( \
            parameterName, number(value), [&] { real(arguments, parameterName, value); }, \
            [&](unsigned other, float with) { \
                if (const auto set = as<void (*)(parameters, unsigned, float)>(find(#withFloat, real_##withFloat))) \
                    set(arguments, other, with); \
            }, \
            [&](unsigned other) { \
                float there = 0.0f; \
                if (const auto get = as<void (*)(parameters, unsigned, float*)>(find(#getter, real_##getter))) \
                    get(arguments, other, &there); \
                return there; \
            }); \
    }
VKPOST_TEXTURE_PARAMETERS(VKPOST_TEXTURE_HOOK)

namespace vkPost::gl::textureHooks
{
    VKPOST_NO_SANITIZE void* hookFor(const char* name, void* real)
    {
        if (std::strncmp(name, "glTex", 5) != 0 && std::strncmp(name, "glSamplerP", 10) != 0)
            return nullptr;
#define VKPOST_TEXTURE_ENTRY(name, withFloat, getter, parameters, arguments, type) {#name, reinterpret_cast<void*>(&name), &real_##name},
        static const Hook hooks[] = {VKPOST_TEXTURE_PARAMETERS(VKPOST_TEXTURE_ENTRY)};
        for (const Hook& hook : hooks)
        {
            if (std::strcmp(name, hook.name) != 0)
                continue;
            hookOf(hook, real);
            static const bool needed = vkPost::gl::textureSettingsAtStart().on();
            return needed ? hook.hook : nullptr;
        }
        return nullptr;
    }
} // namespace vkPost::gl::textureHooks
