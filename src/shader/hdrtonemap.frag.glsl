#version 450
#extension GL_GOOGLE_include_directive : require
// HDR tone mapping for HDR games: fits what a game sends to what the screen can show. Many games send highlights far
// brighter than the screen (up to 10000 nits) and leave it to the screen to clip them, have blacks that are dark gray,
// or look washed out. In linear light (nits, BT.2020):
//   - blackLevel: what the game sends as black is made black (raised blacks), the rest is stretched to keep its range
//   - brightness: everything scaled (a game too dark or too bright overall)
//   - saturation: around the luminance
//   - peak: the highlights above the screen's peak are rolled off to it with the EETF of ITU-R BT.2390 (from gamePeak,
//     the brightest the game sends), on the largest of the three channels so that hues stay
// SDR images are passed on as they are: the effect is for HDR10 and scRGB swapchains.

layout(set=0, binding=0) uniform sampler2D img;

layout(constant_id = 0) const float peak       = 1000.0;  // nits the screen shows
layout(constant_id = 1) const float gamePeak   = 10000.0; // the brightest the game sends
layout(constant_id = 2) const float blackLevel = 0.0;     // nits the game sends for black
layout(constant_id = 3) const float saturation = 1.0;
layout(constant_id = 4) const float brightness = 1.0;
// 0 SDR (gamma encoded), 1 scRGB (linear), 2 HDR10 (PQ)
layout(constant_id = 5) const int   colorEncoding = 0;
#include "hdr.h"

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

float pq(float nits)
{
    return pqEncode(vec3(max(nits, 0.0) / 10000.0)).x;
}

// ITU-R BT.2390 EETF: the PQ signal of the source range (0 to gamePeak) to the target range (0 to peak), linear up to the
// knee and a Hermite spline from there to the peak
float eetf(float signal)
{
    float sourceMax = pq(gamePeak);
    if (peak >= gamePeak || sourceMax <= 0.0)
        return signal;
    float maxLum = pq(peak) / sourceMax;
    float knee   = max(1.5 * maxLum - 0.5, 0.0);
    float e      = clamp(signal / sourceMax, 0.0, 1.0);
    if (e < knee)
        return signal;
    float t  = (e - knee) / max(1.0 - knee, 1e-5);
    float t2 = t * t, t3 = t2 * t;
    float p  = (2.0 * t3 - 3.0 * t2 + 1.0) * knee + (t3 - 2.0 * t2 + t) * (1.0 - knee) + (-2.0 * t3 + 3.0 * t2) * maxLum;
    return min(p, maxLum) * sourceMax;
}

void main()
{
    vec4 color = textureLod(img, textureCoord, 0.0);
    if (colorEncoding == 0)
    {
        fragColor = color;
        return;
    }
    vec3 nits = pqDecode(toSignal(color.rgb)) * 10000.0;
    if (blackLevel > 0.0)
        nits = max(nits - blackLevel, vec3(0.0)) * (gamePeak / max(gamePeak - blackLevel, 1.0));
    nits *= brightness;
    if (saturation != 1.0)
    {
        float luminance = dot(nits, vec3(0.2627, 0.6780, 0.0593)); // BT.2020
        nits                  = max(mix(vec3(luminance), nits, saturation), vec3(0.0));
    }
    float brightest = max(max(nits.r, nits.g), nits.b);
    if (brightest > 0.0)
    {
        float mapped = pqDecode(vec3(eetf(pq(brightest)))).x * 10000.0;
        nits *= mapped / brightest;
    }
    fragColor = vec4(fromSignal(pqEncode(clamp(nits, 0.0, 10000.0) / 10000.0)), color.a);
}
