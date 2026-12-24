#include "gl_api.hpp"

#include <cstring>
#include <string>

namespace vkPost::gl
{
    namespace
    {
        // functions OpenGL ES 3.2 doesn't have, or has as an extension: vkPost works without them there (the runtime looks up
        // the extension ones by the extensions the context lists)
        bool optionalOnEs(const char* name)
        {
            static const char* const names[] = {"glGetDoublev", "glTexStorage1D", "glTextureView", "glDrawBuffer", "glQueryCounter",
                                                "glGetQueryObjectui64v", "glDepthRange", "glPolygonMode", "glLogicOp"};
            for (const char* optional : names)
                if (std::strcmp(name, optional) == 0)
                    return true;
            return false;
        }
    } // namespace

    bool Functions::load(GetProcAddress getProcAddress, const char** missing, bool es)
    {
        // the function; nothing for the optional ones on OpenGL ES (the desktop name can resolve to a stub that isn't valid
        // in ES, and the runtime looks up the extension versions)
        auto find = [&](const char* name) -> void* {
            if (es && optionalOnEs(name))
                return nullptr;
            return getProcAddress(name);
        };
#define VKPOST_GL_LOAD(ret, name, params) \
    name = reinterpret_cast<decltype(name)>(find("gl" #name)); \
    if (!name && !(es && optionalOnEs("gl" #name))) \
    { \
        if (missing) \
            *missing = "gl" #name; \
        return false; \
    }
        VKPOST_GL_FUNCTIONS(VKPOST_GL_LOAD)
#undef VKPOST_GL_LOAD
        ClipControl = reinterpret_cast<decltype(ClipControl)>(es ? nullptr : getProcAddress("glClipControl"));
        GetTextureLevelParameteriv = reinterpret_cast<decltype(GetTextureLevelParameteriv)>(getProcAddress("glGetTextureLevelParameteriv"));
        return true;
    }

    void drawBuffer(const Functions& gl, GLenum buffer)
    {
        if (gl.DrawBuffer)
            gl.DrawBuffer(buffer);
        else
            gl.DrawBuffers(1, &buffer); // OpenGL ES
    }
} // namespace vkPost::gl
