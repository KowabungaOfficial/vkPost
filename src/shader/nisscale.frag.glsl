#version 450
#extension GL_GOOGLE_include_directive : require
// NVIDIA Image Scaling's upscaler (NVScaler, the "NIS_SCALER 1" path of the NVIDIA Image Scaling SDK v1.0.3), for
// vkPost's upscaling (upscale = nis): a 6-tap filter whose 64 phases come from the SDK, plus directional filters along
// the edges it finds (0, 45, 90 and 135 degrees), with the luma sharpening of NIS limited so that it doesn't ring. As a
// fragment shader: the compute shader of the SDK keeps the luma of a tile and its edge map in shared memory, here each
// output pixel reads its 6x6 input pixels. SDR works on the gamma encoded image, HDR on the HDR10 signal with the SDK's
// PQ settings (see hdr.h).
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

layout(set = 0, binding = 0) uniform sampler2D img;

// NVScalerUpdateConfig's values for the sharpness (computed by vkPost, see effect_params.cpp)
layout(constant_id = 0) const float kDetectRatio        = 2.0 * 1127.0 / 1024.0;
layout(constant_id = 1) const float kDetectThres        = 64.0 / 1024.0;
layout(constant_id = 2) const float kMinContrastRatio   = 2.0;
layout(constant_id = 3) const float kRatioNorm          = 1.0 / 8.0;
layout(constant_id = 4) const float kSharpStartY        = 0.45;
layout(constant_id = 5) const float kSharpScaleY        = 1.0 / 0.45;
layout(constant_id = 6) const float kSharpStrengthMin   = 0.4;
layout(constant_id = 7) const float kSharpStrengthScale = 1.2;
layout(constant_id = 8) const float kSharpLimitMin      = 0.14;
layout(constant_id = 9) const float kSharpLimitScale    = 0.36;
layout(constant_id = 10) const bool pqMode              = false; // the luma of the HDR10 signal
layout(constant_id = 11) const int  colorEncoding       = 0;
layout(constant_id = 12) const float inputWidth         = 1.0;
layout(constant_id = 13) const float inputHeight        = 1.0;
layout(constant_id = 14) const float outputWidth        = 1.0;
layout(constant_id = 15) const float outputHeight       = 1.0;
#include "hdr.h"

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

const float kContrastBoost = 1.0;
const float kEps           = 1.0 / 255.0;
const int   kPhaseCount    = 64;

// the SDK's filter banks (coef_scale and coef_usm of NIS_Config.h, the 6 taps it uses): rows 0 to 63 and 64 to 127
layout(set = 1, binding = 0) uniform sampler2D coefficients;

float coefScale(int phase, int tap)
{
    return texelFetch(coefficients, ivec2(tap, phase), 0).r;
}

float coefUsm(int phase, int tap)
{
    return texelFetch(coefficients, ivec2(tap, kPhaseCount + phase), 0).r;
}

float getY(vec3 rgb)
{
    if (pqMode)
        return 0.262 * rgb.r + 0.678 * rgb.g + 0.0593 * rgb.b;
    return 0.2126 * rgb.r + 0.7152 * rgb.g + 0.0722 * rgb.b;
}

// the luma of the 6x6 input pixels around the output pixel, from (floor(src) - 2)
float p[6][6];

vec4 getEdgeMap(int i, int j)
{
    const float g_0   = abs(p[0 + i][0 + j] + p[0 + i][1 + j] + p[0 + i][2 + j] - p[2 + i][0 + j] - p[2 + i][1 + j] - p[2 + i][2 + j]);
    const float g_45  = abs(p[1 + i][0 + j] + p[0 + i][0 + j] + p[0 + i][1 + j] - p[2 + i][1 + j] - p[2 + i][2 + j] - p[1 + i][2 + j]);
    const float g_90  = abs(p[0 + i][0 + j] + p[1 + i][0 + j] + p[2 + i][0 + j] - p[0 + i][2 + j] - p[1 + i][2 + j] - p[2 + i][2 + j]);
    const float g_135 = abs(p[1 + i][0 + j] + p[2 + i][0 + j] + p[2 + i][1 + j] - p[0 + i][1 + j] - p[0 + i][2 + j] - p[1 + i][2 + j]);

    const float g_0_90_max   = max(g_0, g_90);
    const float g_0_90_min   = min(g_0, g_90);
    const float g_45_135_max = max(g_45, g_135);
    const float g_45_135_min = min(g_45, g_135);
    if (g_0_90_max + g_45_135_max == 0.0)
        return vec4(0.0);

    const float e_0_90   = min(g_0_90_max / (g_0_90_max + g_45_135_max), 1.0);
    const float e_45_135 = 1.0 - e_0_90;

    const bool c_0_90     = (g_0_90_max > (g_0_90_min * kDetectRatio)) && (g_0_90_max > kDetectThres) && (g_0_90_max > g_45_135_min);
    const bool c_45_135   = (g_45_135_max > (g_45_135_min * kDetectRatio)) && (g_45_135_max > kDetectThres) && (g_45_135_max > g_0_90_min);
    const bool c_g_0_90   = g_0_90_max == g_0;
    const bool c_g_45_135 = g_45_135_max == g_45;

    const float f_e_0_90   = (c_0_90 && c_45_135) ? e_0_90 : 1.0;
    const float f_e_45_135 = (c_0_90 && c_45_135) ? e_45_135 : 1.0;

    return vec4((c_0_90 && c_g_0_90) ? f_e_0_90 : 0.0,
                (c_0_90 && !c_g_0_90) ? f_e_0_90 : 0.0,
                (c_45_135 && c_g_45_135) ? f_e_45_135 : 0.0,
                (c_45_135 && !c_g_45_135) ? f_e_45_135 : 0.0);
}

float calcLTI(float p0, float p1, float p2, float p3, float p4, float p5, int phaseIndex)
{
    const bool  selector  = phaseIndex <= kPhaseCount / 2;
    float       sel       = selector ? p0 : p3;
    const float a_min     = min(min(p1, p2), sel);
    const float a_max     = max(max(p1, p2), sel);
    sel                   = selector ? p2 : p5;
    const float b_min     = min(min(p3, p4), sel);
    const float b_max     = max(max(p3, p4), sel);
    const float a_cont    = a_max - a_min;
    const float b_cont    = b_max - b_min;
    const float contRatio = max(a_cont, b_cont) / (min(a_cont, b_cont) + kEps);
    return (1.0 - clamp((contRatio - kMinContrastRatio) * kRatioNorm, 0.0, 1.0)) * kContrastBoost;
}

float evalPoly6(float pxl[6], int phase)
{
    float y = 0.0, yUsm = 0.0;
    for (int i = 0; i < 6; ++i)
    {
        y += coefScale(phase, i) * pxl[i];
        yUsm += coefUsm(phase, i) * pxl[i];
    }
    // a piece-wise ramp based on luma: the sharpening and its limit as a function of luma
    const float yScale          = 1.0 - clamp((y - kSharpStartY) * kSharpScaleY, 0.0, 1.0);
    const float ySharpness      = yScale * kSharpStrengthScale + kSharpStrengthMin;
    yUsm *= ySharpness;
    const float ySharpnessLimit = (yScale * kSharpLimitScale + kSharpLimitMin) * y;
    yUsm                        = min(ySharpnessLimit, max(-ySharpnessLimit, yUsm));
    // reduce ringing
    yUsm *= calcLTI(pxl[0], pxl[1], pxl[2], pxl[3], pxl[4], pxl[5], phase);
    return y + yUsm;
}

float filterNormal(int phaseX, int phaseY)
{
    float h = 0.0;
    for (int j = 0; j < 6; ++j)
    {
        float v = 0.0;
        for (int i = 0; i < 6; ++i)
            v += p[i][j] * coefScale(phaseY, i);
        h += v * coefScale(phaseX, j);
    }
    return h;
}

float addDirFilters(float fx, float fy, int phaseX, int phaseY, vec4 w)
{
    float f = 0.0;
    if (w.x > 0.0)
    {
        // 0 degrees
        float interp[6];
        for (int i = 0; i < 6; ++i)
            interp[i] = mix(p[i][2], p[i][3], fx);
        f += evalPoly6(interp, phaseY) * w.x;
    }
    if (w.y > 0.0)
    {
        // 90 degrees
        float interp[6];
        for (int i = 0; i < 6; ++i)
            interp[i] = mix(p[2][i], p[3][i], fy);
        f += evalPoly6(interp, phaseX) * w.y;
    }
    if (w.z > 0.0)
    {
        // 45 degrees
        float phase = 0.5 + 0.5 * (fx - fy);
        float temp[7];
        temp[1] = mix(p[2][1], p[1][2], phase);
        temp[3] = mix(p[3][2], p[2][3], phase);
        temp[5] = mix(p[4][3], p[3][4], phase);
        phase   = phase - 0.5;
        const float a = (phase >= 0.0) ? p[0][2] : p[2][0];
        const float b = (phase >= 0.0) ? p[1][3] : p[3][1];
        const float c = (phase >= 0.0) ? p[2][4] : p[4][2];
        const float d = (phase >= 0.0) ? p[3][5] : p[5][3];
        temp[0] = mix(p[1][1], a, abs(phase));
        temp[2] = mix(p[2][2], b, abs(phase));
        temp[4] = mix(p[3][3], c, abs(phase));
        temp[6] = mix(p[4][4], d, abs(phase));
        float interp[6];
        float along = fx + fy;
        const int first = along >= 1.0 ? 1 : 0;
        if (along >= 1.0)
            along -= 1.0;
        for (int i = 0; i < 6; i++)
            interp[i] = temp[i + first];
        f += evalPoly6(interp, int(along * 64.0)) * w.z;
    }
    if (w.w > 0.0)
    {
        // 135 degrees
        float phase = 0.5 * (fx + fy);
        float temp[7];
        temp[1] = mix(p[3][1], p[4][2], phase);
        temp[3] = mix(p[2][2], p[3][3], phase);
        temp[5] = mix(p[1][3], p[2][4], phase);
        phase   = phase - 0.5;
        const float a = (phase >= 0.0) ? p[5][2] : p[3][0];
        const float b = (phase >= 0.0) ? p[4][3] : p[2][1];
        const float c = (phase >= 0.0) ? p[3][4] : p[1][2];
        const float d = (phase >= 0.0) ? p[2][5] : p[0][3];
        temp[0] = mix(p[4][1], a, abs(phase));
        temp[2] = mix(p[3][2], b, abs(phase));
        temp[4] = mix(p[2][3], c, abs(phase));
        temp[6] = mix(p[1][4], d, abs(phase));
        float interp[6];
        float along = 1.0 + (fx - fy);
        const int first = along >= 1.0 ? 1 : 0;
        if (along >= 1.0)
            along -= 1.0;
        for (int i = 0; i < 6; i++)
            interp[i] = temp[i + first];
        f += evalPoly6(interp, int(along * 64.0)) * w.w;
    }
    return f;
}

void main()
{
    const vec2  scale = vec2(inputWidth / outputWidth, inputHeight / outputHeight);
    const vec2  src   = (floor(gl_FragCoord.xy) + 0.5) * scale - 0.5;
    const vec2  whole = floor(src);
    const vec2  frac  = src - whole;
    const int   phaseX = min(int(frac.x * float(kPhaseCount)), kPhaseCount - 1);
    const int   phaseY = min(int(frac.y * float(kPhaseCount)), kPhaseCount - 1);
    const ivec2 last   = textureSize(img, 0) - 1;
    for (int i = 0; i < 6; i++)
        for (int j = 0; j < 6; j++)
            p[i][j] = getY(toSignal(texelFetch(img, clamp(ivec2(whole) + ivec2(j - 2, i - 2), ivec2(0), last), 0).rgb));

    // the edge maps of the 4 input pixels around, interpolated
    const vec4 e00 = getEdgeMap(1, 1), e01 = getEdgeMap(1, 2), e10 = getEdgeMap(2, 1), e11 = getEdgeMap(2, 2);
    const vec4 w   = mix(mix(e00, e01, frac.x), mix(e10, e11, frac.x), frac.y);

    const float baseWeight = 1.0 - w.x - w.y - w.z - w.w;
    float       y          = filterNormal(phaseX, phaseY) * baseWeight + addDirFilters(frac.x, frac.y, phaseX, phaseY, w);

    // the color of the bilinear sample, moved to the filtered luma
    const vec4 color  = texture(img, (src + 0.5) / vec2(inputWidth, inputHeight));
    vec3       signal = toSignal(color.rgb);
    signal += y - getY(signal);
    fragColor = vec4(fromSignal(clamp(signal, 0.0, 1.0)), color.a);
}
