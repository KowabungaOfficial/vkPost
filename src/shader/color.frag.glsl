#version 450
#extension GL_GOOGLE_include_directive : require
// Basic color correction: vibrance, saturation, contrast, brightness, gamma and white balance (temperature and tint).
// Works on the gamma encoded image like most ReShade color shaders do, and on the HDR10 signal for HDR (see hdr.h).

layout(set=0, binding=0) uniform sampler2D img;

layout(constant_id = 0) const float brightness  = 0.0; // -1 .. 1, added to the color
layout(constant_id = 1) const float contrast    = 1.0; // 0 .. 2, 1 = unchanged
layout(constant_id = 2) const float gamma       = 1.0; // 0.1 .. 10, > 1 brightens dark tones
layout(constant_id = 3) const float saturation  = 1.0; // 0 = grayscale, 1 = unchanged, 2 = double
layout(constant_id = 4) const float vibrance    = 0.0; // -1 .. 1, saturates muted colors more than vivid ones
layout(constant_id = 5) const float temperature = 0.0; // -1 (cooler/blue) .. 1 (warmer/orange)
layout(constant_id = 6) const int   colorEncoding = 0;
layout(constant_id = 7) const float tint        = 0.0; // -1 (greener) .. 1 (more magenta), with temperature the white balance
#include "hdr.h"

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

const vec3 lumaCoefficients = vec3(0.2126, 0.7152, 0.0722);

void main()
{
    vec4 inputColor = textureLod(img, textureCoord, 0.0);
    vec3 color = toSignal(inputColor.rgb);

    // white balance, keeps the luminance roughly the same
    color *= vec3(1.0 + 0.1 * temperature, 1.0, 1.0 - 0.1 * temperature);
    color *= vec3(1.0 + 0.05 * tint, 1.0 - 0.1 * tint, 1.0 + 0.05 * tint);

    // vibrance: the less saturated a pixel is, the more it is affected
    float luma = dot(color, lumaCoefficients);
    float currentSaturation = max(color.r, max(color.g, color.b)) - min(color.r, min(color.g, color.b));
    color = mix(vec3(luma), color, 1.0 + vibrance * (1.0 - currentSaturation));

    color = mix(vec3(luma), color, saturation);

    color = (color - 0.5) * contrast + 0.5;
    color += brightness;

    color = pow(clamp(color, 0.0, 1.0), vec3(1.0 / gamma));

    fragColor = vec4(fromSignal(color), inputColor.a);
}
