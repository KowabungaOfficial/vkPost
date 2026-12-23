#include "gl_api.hpp"

namespace vkPost::gl
{
    bool Functions::load(GetProcAddress getProcAddress, const char** missing)
    {
#define VKPOST_GL_LOAD(ret, name, params) \
    name = reinterpret_cast<decltype(name)>(getProcAddress("gl" #name)); \
    if (!name) \
    { \
        if (missing) \
            *missing = "gl" #name; \
        return false; \
    }
        VKPOST_GL_FUNCTIONS(VKPOST_GL_LOAD)
#undef VKPOST_GL_LOAD
        ClipControl = reinterpret_cast<decltype(ClipControl)>(getProcAddress("glClipControl"));
        return true;
    }
} // namespace vkPost::gl
