#pragma once

namespace vkPost::gl
{
    // anisotropicFiltering and textureLodBias in OpenGL games: both belong to the textures and sampler objects, so vkPost sets
    // them when the game says how one is to be filtered (glTexParameter, glSamplerParameter, glTextureParameter).
    namespace textureHooks
    {
        // The hook for one of these functions, with the real one the game found recorded; nullptr if there is none, or nothing
        // to do for it
        void* hookFor(const char* name, void* real);
    } // namespace textureHooks
} // namespace vkPost::gl
