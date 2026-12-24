#version 450
#extension GL_GOOGLE_include_directive : require
// Vignette: darkens the image towards its corners, round on every aspect ratio. As strong in HDR as in SDR: the
// darkening of a gamma encoded value by a factor is applied to the light of HDR images.

layout(set=0, binding=0) uniform sampler2D img;

layout(constant_id = 0) const float strength  = 0.4;  // 0 = none, 1 = black corners
layout(constant_id = 1) const float radius    = 0.6;  // where it starts: 0 = the center, 1 = the corners
layout(constant_id = 2) const float softness  = 0.6;  // how far it fades in after radius, 0.01 .. 2
layout(constant_id = 3) const float screenWidth  = 1920;
layout(constant_id = 4) const float screenHeight = 1080;
// 0 SDR (gamma encoded), 1 scRGB (linear), 2 HDR10 (PQ)
layout(constant_id = 5) const int   colorEncoding = 0;
#include "hdr.h"

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

void main()
{
    vec4  color  = textureLod(img, textureCoord, 0.0);
    // 0 at the center, 1 in the corners
    vec2  aspect = vec2(screenWidth / screenHeight, 1.0);
    float d      = length((textureCoord - 0.5) * aspect) / length(0.5 * aspect);
    float factor = 1.0 - strength * smoothstep(radius, radius + max(softness, 0.01), d);

    vec3 result;
    if (colorEncoding == 1)
    {
        // linear light: a gamma encoded value times factor is the light times about factor^2.2
        result = color.rgb * pow(factor, 2.2);
    }
    else if (colorEncoding == 2)
    {
        result = pqEncode(pqDecode(color.rgb) * pow(factor, 2.2));
    }
    else
    {
        result = color.rgb * factor;
    }
    fragColor = vec4(result, color.a);
}
