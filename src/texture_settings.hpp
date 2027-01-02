#ifndef TEXTURE_SETTINGS_HPP_INCLUDED
#define TEXTURE_SETTINGS_HPP_INCLUDED

#include <cstdint>
#include <string>

#include "config.hpp"
#include "upscaling.hpp"

// anisotropicFiltering and textureLodBias: the game's textures are read sharper. Both belong to the samplers that the game
// makes (and to the textures, in OpenGL), mostly while it loads: so they are decided when it starts.

namespace vkPost
{
    struct TextureSettings
    {
        float anisotropy = 0.0f; // at least this much anisotropic filtering, 0 to leave it to the game
        float lodBias    = 0.0f; // added to the game's: below 0 a larger level of the texture is read

        bool on() const
        {
            return anisotropy > 1.0f || lodBias != 0.0f;
        }
    };

    // off (or an unknown word, error: what was wrong), 2, 4, 8 or 16
    float parseAnisotropy(const std::string& text, std::string* error = nullptr);

    // How many of the screen's pixels the game's picture has in each direction when it is upscaled, 1 if it isn't. The game
    // reads textures for the smaller picture, which look blurred in the larger one. (Not for pixel art's upscalers.)
    // screenWidth: for renderResolution, 0 if it isn't known.
    double upscaledTextureScale(Config* config, UpscaleMode mode, uint32_t screenWidth);

    // scale: of upscaledTextureScale
    TextureSettings textureSettings(Config* config, double scale);
} // namespace vkPost

#endif // TEXTURE_SETTINGS_HPP_INCLUDED
