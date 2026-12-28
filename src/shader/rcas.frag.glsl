#version 450
#extension GL_GOOGLE_include_directive : require
// RCAS (Robust Contrast Adaptive Sharpening), the sharpening pass of AMD FidelityFX Super Resolution 1, without the
// upscaling: it sharpens with the most it can without clipping, from the 4 neighbors of each pixel, and can leave
// noise alone. Works on the gamma encoded image, and on the HDR10 signal for HDR (see hdr.h).
//
// Based on ffx_fsr1.h of FidelityFX Super Resolution 1, as in the current FidelityFX SDK (v2.4.0, with its lower limiter):
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

layout(set=0, binding=0) uniform sampler2D img;

// 0 = off .. 1 = the most RCAS does. FSR's sharpness in stops s (0 = the most) is 2^-s here: 0.2 stops is 0.87
layout(constant_id = 0) const float sharpness = 0.8;
// less sharpening where a pixel differs from all of its neighbors (noise, film grain)
layout(constant_id = 1) const bool  denoise = false;
layout(constant_id = 2) const int   colorEncoding = 0;
// the result stays within its neighbors' range (upscaling in HDR: no highlights brighter than the picture's, which the
// steep top of the HDR10 signal would make much brighter)
layout(constant_id = 3) const bool  keepRange = false;
#include "hdr.h"

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

// how much the result may differ from the pixel, as a share of the neighborhood (FSR_RCAS_LIMIT)
const float rcasLimit = 0.25 - (1.0 / 16.0);

// texel offsets must be constants: a macro
#define load(offset) toSignal(textureLodOffset(img, textureCoord, 0.0, offset).rgb)

float maxOf3(float a, float b, float c)
{
    return max(a, max(b, c));
}

float minOf3(float a, float b, float c)
{
    return min(a, min(b, c));
}

void main()
{
    //    b
    //  d e f
    //    h
    vec4 center = textureLod(img, textureCoord, 0.0);
    vec3 b = load(ivec2( 0, -1));
    vec3 d = load(ivec2(-1,  0));
    vec3 e = toSignal(center.rgb);
    vec3 f = load(ivec2( 1,  0));
    vec3 h = load(ivec2( 0,  1));

    // luma times 2
    float bL = b.b * 0.5 + (b.r * 0.5 + b.g);
    float dL = d.b * 0.5 + (d.r * 0.5 + d.g);
    float eL = e.b * 0.5 + (e.r * 0.5 + e.g);
    float fL = f.b * 0.5 + (f.r * 0.5 + f.g);
    float hL = h.b * 0.5 + (h.r * 0.5 + h.g);

    // noise: how much the pixel differs from the average of its neighbors, relative to the range of the neighborhood
    float nz = 0.25 * bL + 0.25 * dL + 0.25 * fL + 0.25 * hL - eL;
    float range = maxOf3(maxOf3(bL, dL, eL), fL, hL) - minOf3(minOf3(bL, dL, eL), fL, hL);
    nz = clamp(abs(nz) / max(range, 1.0 / 65536.0), 0.0, 1.0);
    nz = -0.5 * nz + 1.0;

    // min and max of the ring
    vec3 mn4 = min(min(min(b, d), f), h);
    vec3 mx4 = max(max(max(b, d), f), h);

    // the most negative weight of the ring that keeps the result within 0 and 1 (the limiters of FSR, made safe for
    // flat black and white, where they divide 0 by 0)
    // the lower limiter of the current FidelityFX SDK (FSR 3.1's RCAS): a pixel darker than all of its neighbors (a thin
    // dark line, a dark outline) isn't darkened further, which made the dark halos of the first RCAS
    float lowerLimiter = clamp(eL / max(min(minOf3(bL, dL, fL), hL), 1.0 / 65536.0), 0.0, 1.0);
    vec3 hitMin = min(mn4, e) / max(4.0 * mx4, vec3(1.0 / 65536.0)) * lowerLimiter;
    vec3 hitMax = (1.0 - max(mx4, e)) / min(4.0 * mn4 - 4.0, vec3(-1.0 / 65536.0));
    vec3 lobeRGB = max(-hitMin, hitMax);
    float lobe = max(-rcasLimit, min(maxOf3(lobeRGB.r, lobeRGB.g, lobeRGB.b), 0.0)) * sharpness;
    if (denoise)
    {
        lobe *= nz;
    }

    vec3 result = (lobe * (b + d + h + f) + e) / (4.0 * lobe + 1.0);
    if (keepRange)
        result = clamp(result, min(mn4, e), max(mx4, e));
    fragColor = vec4(fromSignal(result), center.a);
}
