#version 450
#extension GL_GOOGLE_include_directive : require
// NVIDIA Image Scaling's sharpening (NVSharpen, the "NIS_SCALER 0" path of the NVIDIA Image Scaling SDK v1.0.3), the
// successor of the GeForce Experience sharpening filter that dls is based on: a directional unsharp mask along the edges
// it finds (0, 45, 90 and 135 degrees), limited by the brightness and the local contrast so that it doesn't ring. As a
// fragment shader: the compute shader of the SDK only keeps the luma of a tile in shared memory, the result is the same.
// SDR works on the gamma encoded image, HDR on the HDR10 signal with the SDK's PQ settings (see hdr.h).
//
// Based on NIS_Scaler.h and NIS_Config.h of the NVIDIA Image Scaling SDK:
// The MIT License(MIT)
//
// Copyright(c) 2022 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of
// this software and associated documentation files(the "Software"), to deal in
// the Software without restriction, including without limitation the rights to
// use, copy, modify, merge, publish, distribute, sublicense, and / or sell copies of
// the Software, and to permit persons to whom the Software is furnished to do so,
// subject to the following conditions :
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
// FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
// IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
// CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

layout(set=0, binding=0) uniform sampler2D img;

// NVSharpenUpdateConfig's values for the sharpness (computed by vkPost, see effect_params.cpp)
layout(constant_id = 0)  const float kDetectRatio        = 2.0 * 1127.0 / 1024.0;
layout(constant_id = 1)  const float kDetectThres        = 64.0 / 1024.0;
layout(constant_id = 2)  const float kMinContrastRatio   = 2.0;
layout(constant_id = 3)  const float kRatioNorm          = 1.0 / 8.0;
layout(constant_id = 4)  const float kSharpStartY        = 0.45;
layout(constant_id = 5)  const float kSharpScaleY        = 1.0 / 0.45;
layout(constant_id = 6)  const float kSharpStrengthMin   = 0.4;
layout(constant_id = 7)  const float kSharpStrengthScale = 1.2;
layout(constant_id = 8)  const float kSharpLimitMin      = 0.14;
layout(constant_id = 9)  const float kSharpLimitScale    = 0.36;
layout(constant_id = 10) const bool  pqMode              = false; // the luma of the HDR10 signal
layout(constant_id = 11) const int   colorEncoding       = 0;
#include "hdr.h"

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

const float kContrastBoost = 1.0;
const float kEps           = 1.0 / 255.0;

float getY(vec3 rgb)
{
    if (pqMode)
        return 0.262 * rgb.r + 0.678 * rgb.g + 0.0593 * rgb.b;
    return 0.2126 * rgb.r + 0.7152 * rgb.g + 0.0722 * rgb.b;
}

// p[row][column] around the pixel: p[2][2] is the pixel itself
vec4 getEdgeMap(float p[5][5])
{
    int i = 1, j = 1;
    float g_0   = abs(p[0 + i][0 + j] + p[0 + i][1 + j] + p[0 + i][2 + j] - p[2 + i][0 + j] - p[2 + i][1 + j] - p[2 + i][2 + j]);
    float g_45  = abs(p[1 + i][0 + j] + p[0 + i][0 + j] + p[0 + i][1 + j] - p[2 + i][1 + j] - p[2 + i][2 + j] - p[1 + i][2 + j]);
    float g_90  = abs(p[0 + i][0 + j] + p[1 + i][0 + j] + p[2 + i][0 + j] - p[0 + i][2 + j] - p[1 + i][2 + j] - p[2 + i][2 + j]);
    float g_135 = abs(p[1 + i][0 + j] + p[2 + i][0 + j] + p[2 + i][1 + j] - p[0 + i][1 + j] - p[0 + i][2 + j] - p[1 + i][2 + j]);

    float g_0_90_max   = max(g_0, g_90);
    float g_0_90_min   = min(g_0, g_90);
    float g_45_135_max = max(g_45, g_135);
    float g_45_135_min = min(g_45, g_135);

    if (g_0_90_max + g_45_135_max == 0.0)
        return vec4(0.0);

    float e_0_90   = min(g_0_90_max / (g_0_90_max + g_45_135_max), 1.0);
    float e_45_135 = 1.0 - e_0_90;

    bool c_0_90     = (g_0_90_max > (g_0_90_min * kDetectRatio)) && (g_0_90_max > kDetectThres) && (g_0_90_max > g_45_135_min);
    bool c_45_135   = (g_45_135_max > (g_45_135_min * kDetectRatio)) && (g_45_135_max > kDetectThres) && (g_45_135_max > g_0_90_min);
    bool c_g_0_90   = g_0_90_max == g_0;
    bool c_g_45_135 = g_45_135_max == g_45;

    float f_e_0_90   = (c_0_90 && c_45_135) ? e_0_90 : 1.0;
    float f_e_45_135 = (c_0_90 && c_45_135) ? e_45_135 : 1.0;

    float weight_0   = (c_0_90 && c_g_0_90) ? f_e_0_90 : 0.0;
    float weight_90  = (c_0_90 && !c_g_0_90) ? f_e_0_90 : 0.0;
    float weight_45  = (c_45_135 && c_g_45_135) ? f_e_45_135 : 0.0;
    float weight_135 = (c_45_135 && !c_g_45_135) ? f_e_45_135 : 0.0;

    return vec4(weight_0, weight_90, weight_45, weight_135);
}

float calcLTIFast(float y[5])
{
    float a_min = min(min(y[0], y[1]), y[2]);
    float a_max = max(max(y[0], y[1]), y[2]);
    float b_min = min(min(y[2], y[3]), y[4]);
    float b_max = max(max(y[2], y[3]), y[4]);

    float a_cont = a_max - a_min;
    float b_cont = b_max - b_min;

    float cont_ratio = max(a_cont, b_cont) / (min(a_cont, b_cont) + kEps);
    return (1.0 - clamp((cont_ratio - kMinContrastRatio) * kRatioNorm, 0.0, 1.0)) * kContrastBoost;
}

float evalUSM(float pxl[5], float sharpnessStrength, float sharpnessLimit)
{
    // USM profile
    float y_usm = -0.6001 * pxl[1] + 1.2002 * pxl[2] - 0.6001 * pxl[3];
    // boost USM profile
    y_usm *= sharpnessStrength;
    // clamp to the limit
    y_usm = min(sharpnessLimit, max(-sharpnessLimit, y_usm));
    // reduce ringing
    y_usm *= calcLTIFast(pxl);
    return y_usm;
}

vec4 getDirUSM(float p[5][5])
{
    // sharpness boost & limit are the same for all directions
    float scaleY = 1.0 - clamp((p[2][2] - kSharpStartY) * kSharpScaleY, 0.0, 1.0);
    // scale the ramp to sharpen as a function of luma
    float sharpnessStrength = scaleY * kSharpStrengthScale + kSharpStrengthMin;
    // scale the ramp to limit USM as a function of luma
    float sharpnessLimit = (scaleY * kSharpLimitScale + kSharpLimitMin) * p[2][2];

    vec4 rval;
    float interp[5];
    // 0 deg filter
    for (int i = 0; i < 5; ++i)
        interp[i] = p[i][2];
    rval.x = evalUSM(interp, sharpnessStrength, sharpnessLimit);
    // 90 deg filter
    for (int i = 0; i < 5; ++i)
        interp[i] = p[2][i];
    rval.y = evalUSM(interp, sharpnessStrength, sharpnessLimit);
    // 45 deg filter
    interp[0] = p[1][1];
    interp[1] = mix(p[2][1], p[1][2], 0.5);
    interp[2] = p[2][2];
    interp[3] = mix(p[3][2], p[2][3], 0.5);
    interp[4] = p[3][3];
    rval.z = evalUSM(interp, sharpnessStrength, sharpnessLimit);
    // 135 deg filter
    interp[0] = p[3][1];
    interp[1] = mix(p[3][2], p[2][1], 0.5);
    interp[2] = p[2][2];
    interp[3] = mix(p[2][3], p[1][2], 0.5);
    interp[4] = p[1][3];
    rval.w = evalUSM(interp, sharpnessStrength, sharpnessLimit);
    return rval;
}

void main()
{
    // the luma of the 5x5 pixels around this one (texel offsets have to be constants: unrolled by the compiler)
    float p[5][5];
    for (int i = 0; i < 5; ++i)
    {
        for (int j = 0; j < 5; ++j)
        {
            ivec2 offset = ivec2(j - 2, i - 2);
            p[i][j] = getY(toSignal(texelFetch(img, clamp(ivec2(gl_FragCoord.xy) + offset, ivec2(0), textureSize(img, 0) - 1), 0).rgb));
        }
    }

    // the directional filters, weighted by the edges found
    vec4  dirUSM = getDirUSM(p);
    vec4  w      = getEdgeMap(p);
    float usmY   = dirUSM.x * w.x + dirUSM.y * w.y + dirUSM.z * w.z + dirUSM.w * w.w;

    // the pixel, with the sharpened luma
    vec4 color  = textureLod(img, textureCoord, 0.0);
    vec3       signal = toSignal(color.rgb) + usmY;
    // SDR and HDR10 can't hold more than 0 to 1, float images (scRGB) are kept within the HDR10 signal's range
    signal = clamp(signal, 0.0, 1.0);
    fragColor = vec4(fromSignal(signal), color.a);
}
