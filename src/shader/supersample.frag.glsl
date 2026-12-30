#version 450
#extension GL_GOOGLE_include_directive : require
// Supersampling: the picture the game rendered at more pixels than the window has, scaled down to it. Every pixel of the
// window is the weighted average of all the game's pixels around it, with the cubic filter of Mitchell and Netravali (from
// a soft B-spline to the sharp Catmull-Rom), in linear light like on a real screen. One direction at a time: this runs
// twice, first across into an image of the window's width that keeps linear light, then down into the window.

layout(set = 0, binding = 0) uniform sampler2D img;

layout(constant_id = 0) const bool  down          = false; // the second pass
layout(constant_id = 1) const float inputSize     = 1.0;   // in this pass's direction
layout(constant_id = 2) const float outputSize    = 1.0;
layout(constant_id = 3) const float sharpness     = 0.7;
layout(constant_id = 4) const int   encoding      = 0; // the picture: 0 SDR, 1 scRGB, 2 HDR10
layout(constant_id = 5) const int   colorEncoding = 0;
#include "hdr.h"

layout(location = 0) out vec4 fragColor;

// linear light, 1.0 is SDR's white. HDR highlights are pressed together below 1.0 for the averages: one very bright pixel
// among dark ones would otherwise decide alone, and the edge would look as if it hadn't been smoothed
vec3 toLight(vec3 color)
{
    if (encoding == 0)
        return mix(color / 12.92, pow((max(color, vec3(0.0)) + 0.055) / 1.055, vec3(2.4)), greaterThan(color, vec3(0.04045)));
    vec3 light = encoding == 2 ? pqDecode(color) * (10000.0 / 203.0) : color * (80.0 / 203.0);
    return light / (1.0 + max(abs(light.r), max(abs(light.g), abs(light.b))));
}

vec3 fromLight(vec3 light)
{
    if (encoding == 0)
        return mix(light * 12.92, 1.055 * pow(max(light, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055, greaterThan(light, vec3(0.0031308)));
    light /= max(1.0 - max(abs(light.r), max(abs(light.g), abs(light.b))), 1.0e-4);
    return encoding == 2 ? pqEncode(light * (203.0 / 10000.0)) : light * (203.0 / 80.0);
}

float weightAt(float x)
{
    float b = 1.0 - sharpness;
    float c = 0.5 * sharpness;
    x       = abs(x);
    if (x < 1.0)
        return ((12.0 - 9.0 * b - 6.0 * c) * x * x * x + (-18.0 + 12.0 * b + 6.0 * c) * x * x + (6.0 - 2.0 * b)) / 6.0;
    if (x < 2.0)
        return ((-b - 6.0 * c) * x * x * x + (6.0 * b + 30.0 * c) * x * x + (-12.0 * b - 48.0 * c) * x + (8.0 * b + 24.0 * c)) / 6.0;
    return 0.0;
}

void main()
{
    ivec2 at     = ivec2(gl_FragCoord.xy);
    float ratio  = inputSize / outputSize;
    float center = (float(down ? at.y : at.x) + 0.5) * ratio;
    int   first  = int(ceil(center - 2.0 * ratio - 0.5));
    int   last   = int(floor(center + 2.0 * ratio - 0.5));
    int   end    = int(inputSize) - 1;

    vec4  sum   = vec4(0.0);
    float total = 0.0;
    vec4  low   = vec4(1.0e9);
    vec4  high  = vec4(-1.0e9);
    for (int i = first; i <= last; i++)
    {
        int   j     = clamp(i, 0, end);
        vec4  texel = texelFetch(img, down ? ivec2(at.x, j) : ivec2(j, at.y), 0);
        float x     = (float(i) + 0.5 - center) / ratio;
        float w     = weightAt(x);
        if (!down)
            texel.rgb = toLight(texel.rgb);
        sum += w * texel;
        total += w;
        // no brighter or darker than the pixels that it stands for: no halos around edges
        if (abs(x) <= 1.0)
        {
            low  = min(low, texel);
            high = max(high, texel);
        }
    }
    vec4 result = clamp(sum / total, low, high);
    if (down)
        result.rgb = fromLight(result.rgb);
    fragColor = result;
}
