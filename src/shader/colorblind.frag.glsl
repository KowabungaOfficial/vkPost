#version 450
#extension GL_GOOGLE_include_directive : require
// Color vision deficiency: correction (daltonization) or simulation of protanopia (no red cones), deuteranopia (no green
// cones), tritanopia (no blue cones) and achromatopsia (no color vision).
//
// Simulation: the matrices of Machado, Oliveira and Fernandes, "A Physiologically-based Model for Simulation of Color
// Vision Deficiency" (IEEE TVCG 2009) for the full deficiency, applied to linear BT.709 light; a strength below 1.0 mixes
// the result with the original, for the milder anomalous trichromacies (protanomaly, deuteranomaly, tritanomaly).
// Correction: what a person with the deficiency can't see (the original minus the simulation) is moved to the
// colors they can tell apart, as in Fidaner, Lin and Ozguven's daltonization: for protanopia and deuteranopia the lost
// red-green difference goes to green and blue, for tritanopia the lost blue-yellow difference to red and green.
// Works in linear light for SDR, scRGB and HDR10 (see hdr.h), so highlights keep their brightness.

layout(set=0, binding=0) uniform sampler2D img;

layout(constant_id = 0) const int   deficiency = 1;   // 0 protanopia, 1 deuteranopia, 2 tritanopia, 3 achromatopsia
layout(constant_id = 1) const bool  simulate   = false; // show what it looks like instead of correcting it
layout(constant_id = 2) const float strength   = 1.0; // 0 .. 1: of the simulated deficiency, or of the correction
// 0 SDR (gamma encoded), 1 scRGB (linear), 2 HDR10 (PQ)
layout(constant_id = 3) const int   colorEncoding = 0;
#include "hdr.h"

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

// v * mat3(rows): the rows of the papers' matrices
const mat3 protanopia   = mat3(vec3(0.152286, 1.052583, -0.204868),
                               vec3(0.114503, 0.786281, 0.099216),
                               vec3(-0.003882, -0.048116, 1.051998));
const mat3 deuteranopia = mat3(vec3(0.367322, 0.860646, -0.227968),
                               vec3(0.280085, 0.672501, 0.047413),
                               vec3(-0.011820, 0.042940, 0.968881));
const mat3 tritanopia   = mat3(vec3(1.255528, -0.076749, -0.178779),
                               vec3(-0.078411, 0.930809, 0.147602),
                               vec3(0.004733, 0.691367, 0.303900));

vec3 srgbToLinear(vec3 c)
{
    c = clamp(c, 0.0, 1.0);
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

vec3 linearToSrgb(vec3 c)
{
    c = clamp(c, 0.0, 1.0);
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}

// the image as linear BT.709 light (any scale: everything below is linear)
vec3 toLinear(vec3 c)
{
    if (colorEncoding == 1)
        return c;
    if (colorEncoding == 2)
        return (pqDecode(c) * bt2020To709) * (10000.0 / 80.0);
    return srgbToLinear(c);
}

vec3 fromLinear(vec3 c)
{
    if (colorEncoding == 1)
        return c;
    if (colorEncoding == 2)
        return pqEncode(max((c * bt709To2020) * (80.0 / 10000.0), vec3(0.0)));
    return linearToSrgb(c);
}

vec3 simulated(vec3 c, float amount)
{
    vec3 full;
    if (deficiency == 0)
        full = c * protanopia;
    else if (deficiency == 1)
        full = c * deuteranopia;
    else if (deficiency == 2)
        full = c * tritanopia;
    else
        full = vec3(dot(c, vec3(0.2126, 0.7152, 0.0722)));
    return mix(c, full, amount);
}

void main()
{
    vec4 color  = textureLod(img, textureCoord, 0.0);
    vec3 linear = toLinear(color.rgb);
    vec3 result;
    if (simulate)
    {
        result = simulated(linear, strength);
    }
    else if (deficiency == 3)
    {
        // nothing to move the colors to: unchanged
        result = linear;
    }
    else
    {
        vec3 lost = linear - simulated(linear, 1.0);
        vec3 shift;
        if (deficiency == 2)
            shift = vec3(lost.r + 0.7 * lost.b, lost.g + 0.7 * lost.b, 0.0);
        else
            shift = vec3(0.0, 0.7 * lost.r + lost.g, 0.7 * lost.r + lost.b);
        result = linear + strength * shift;
    }
    // SDR: the brightest color the image can hold; HDR keeps highlights and colors outside of BT.709 (scRGB)
    if (colorEncoding == 0)
        result = clamp(result, 0.0, 1.0);
    fragColor = vec4(fromLinear(result), color.a);
}
