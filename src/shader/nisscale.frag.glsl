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

// the SDK's filter banks (coef_scale and coef_usm of NIS_Config.h, the 6 taps it uses)
const float coefScale[64][6] = float[64][6](
    float[6](0.0, 0.0, 1.0000, 0.0, 0.0, 0.0),
    float[6](0.0029, -0.0127, 1.0000, 0.0132, -0.0034, 0.0),
    float[6](0.0063, -0.0249, 0.9985, 0.0269, -0.0068, 0.0),
    float[6](0.0088, -0.0361, 0.9956, 0.0415, -0.0103, 0.0005),
    float[6](0.0117, -0.0474, 0.9932, 0.0562, -0.0142, 0.0005),
    float[6](0.0142, -0.0576, 0.9897, 0.0713, -0.0181, 0.0005),
    float[6](0.0166, -0.0674, 0.9844, 0.0874, -0.0220, 0.0010),
    float[6](0.0186, -0.0762, 0.9785, 0.1040, -0.0264, 0.0015),
    float[6](0.0205, -0.0850, 0.9727, 0.1206, -0.0308, 0.0020),
    float[6](0.0225, -0.0928, 0.9648, 0.1382, -0.0352, 0.0024),
    float[6](0.0239, -0.1006, 0.9575, 0.1558, -0.0396, 0.0029),
    float[6](0.0254, -0.1074, 0.9487, 0.1738, -0.0439, 0.0034),
    float[6](0.0264, -0.1138, 0.9390, 0.1929, -0.0488, 0.0044),
    float[6](0.0278, -0.1191, 0.9282, 0.2119, -0.0537, 0.0049),
    float[6](0.0288, -0.1245, 0.9170, 0.2310, -0.0581, 0.0059),
    float[6](0.0293, -0.1294, 0.9058, 0.2510, -0.0630, 0.0063),
    float[6](0.0303, -0.1333, 0.8926, 0.2710, -0.0679, 0.0073),
    float[6](0.0308, -0.1367, 0.8789, 0.2915, -0.0728, 0.0083),
    float[6](0.0308, -0.1401, 0.8657, 0.3120, -0.0776, 0.0093),
    float[6](0.0313, -0.1426, 0.8506, 0.3330, -0.0825, 0.0103),
    float[6](0.0313, -0.1445, 0.8354, 0.3540, -0.0874, 0.0112),
    float[6](0.0313, -0.1460, 0.8193, 0.3755, -0.0923, 0.0122),
    float[6](0.0313, -0.1470, 0.8022, 0.3965, -0.0967, 0.0137),
    float[6](0.0308, -0.1479, 0.7856, 0.4185, -0.1016, 0.0146),
    float[6](0.0303, -0.1479, 0.7681, 0.4399, -0.1060, 0.0156),
    float[6](0.0298, -0.1479, 0.7505, 0.4614, -0.1104, 0.0166),
    float[6](0.0293, -0.1470, 0.7314, 0.4829, -0.1147, 0.0181),
    float[6](0.0288, -0.1460, 0.7119, 0.5049, -0.1187, 0.0190),
    float[6](0.0278, -0.1445, 0.6929, 0.5264, -0.1226, 0.0200),
    float[6](0.0273, -0.1431, 0.6724, 0.5479, -0.1260, 0.0215),
    float[6](0.0264, -0.1411, 0.6528, 0.5693, -0.1299, 0.0225),
    float[6](0.0254, -0.1387, 0.6323, 0.5903, -0.1328, 0.0234),
    float[6](0.0244, -0.1357, 0.6113, 0.6113, -0.1357, 0.0244),
    float[6](0.0234, -0.1328, 0.5903, 0.6323, -0.1387, 0.0254),
    float[6](0.0225, -0.1299, 0.5693, 0.6528, -0.1411, 0.0264),
    float[6](0.0215, -0.1260, 0.5479, 0.6724, -0.1431, 0.0273),
    float[6](0.0200, -0.1226, 0.5264, 0.6929, -0.1445, 0.0278),
    float[6](0.0190, -0.1187, 0.5049, 0.7119, -0.1460, 0.0288),
    float[6](0.0181, -0.1147, 0.4829, 0.7314, -0.1470, 0.0293),
    float[6](0.0166, -0.1104, 0.4614, 0.7505, -0.1479, 0.0298),
    float[6](0.0156, -0.1060, 0.4399, 0.7681, -0.1479, 0.0303),
    float[6](0.0146, -0.1016, 0.4185, 0.7856, -0.1479, 0.0308),
    float[6](0.0137, -0.0967, 0.3965, 0.8022, -0.1470, 0.0313),
    float[6](0.0122, -0.0923, 0.3755, 0.8193, -0.1460, 0.0313),
    float[6](0.0112, -0.0874, 0.3540, 0.8354, -0.1445, 0.0313),
    float[6](0.0103, -0.0825, 0.3330, 0.8506, -0.1426, 0.0313),
    float[6](0.0093, -0.0776, 0.3120, 0.8657, -0.1401, 0.0308),
    float[6](0.0083, -0.0728, 0.2915, 0.8789, -0.1367, 0.0308),
    float[6](0.0073, -0.0679, 0.2710, 0.8926, -0.1333, 0.0303),
    float[6](0.0063, -0.0630, 0.2510, 0.9058, -0.1294, 0.0293),
    float[6](0.0059, -0.0581, 0.2310, 0.9170, -0.1245, 0.0288),
    float[6](0.0049, -0.0537, 0.2119, 0.9282, -0.1191, 0.0278),
    float[6](0.0044, -0.0488, 0.1929, 0.9390, -0.1138, 0.0264),
    float[6](0.0034, -0.0439, 0.1738, 0.9487, -0.1074, 0.0254),
    float[6](0.0029, -0.0396, 0.1558, 0.9575, -0.1006, 0.0239),
    float[6](0.0024, -0.0352, 0.1382, 0.9648, -0.0928, 0.0225),
    float[6](0.0020, -0.0308, 0.1206, 0.9727, -0.0850, 0.0205),
    float[6](0.0015, -0.0264, 0.1040, 0.9785, -0.0762, 0.0186),
    float[6](0.0010, -0.0220, 0.0874, 0.9844, -0.0674, 0.0166),
    float[6](0.0005, -0.0181, 0.0713, 0.9897, -0.0576, 0.0142),
    float[6](0.0005, -0.0142, 0.0562, 0.9932, -0.0474, 0.0117),
    float[6](0.0005, -0.0103, 0.0415, 0.9956, -0.0361, 0.0088),
    float[6](0.0, -0.0068, 0.0269, 0.9985, -0.0249, 0.0063),
    float[6](0.0, -0.0034, 0.0132, 1.0000, -0.0127, 0.0029));
const float coefUsm[64][6] = float[64][6](
    float[6](0.0, -0.6001, 1.2002, -0.6001, 0.0, 0.0),
    float[6](0.0029, -0.6084, 1.1987, -0.5903, -0.0029, 0.0),
    float[6](0.0049, -0.6147, 1.1958, -0.5791, -0.0068, 0.0005),
    float[6](0.0073, -0.6196, 1.1890, -0.5659, -0.0103, 0.0),
    float[6](0.0093, -0.6235, 1.1802, -0.5513, -0.0151, 0.0),
    float[6](0.0112, -0.6265, 1.1699, -0.5352, -0.0195, 0.0005),
    float[6](0.0122, -0.6270, 1.1582, -0.5181, -0.0259, 0.0005),
    float[6](0.0142, -0.6284, 1.1455, -0.5005, -0.0317, 0.0005),
    float[6](0.0156, -0.6265, 1.1274, -0.4790, -0.0386, 0.0005),
    float[6](0.0166, -0.6235, 1.1089, -0.4570, -0.0454, 0.0010),
    float[6](0.0176, -0.6187, 1.0879, -0.4346, -0.0532, 0.0010),
    float[6](0.0181, -0.6138, 1.0659, -0.4102, -0.0615, 0.0015),
    float[6](0.0190, -0.6069, 1.0405, -0.3843, -0.0698, 0.0015),
    float[6](0.0195, -0.6006, 1.0161, -0.3574, -0.0796, 0.0020),
    float[6](0.0200, -0.5928, 0.9893, -0.3286, -0.0898, 0.0024),
    float[6](0.0200, -0.5820, 0.9580, -0.2988, -0.1001, 0.0029),
    float[6](0.0200, -0.5728, 0.9292, -0.2690, -0.1104, 0.0034),
    float[6](0.0200, -0.5620, 0.8975, -0.2368, -0.1226, 0.0039),
    float[6](0.0205, -0.5498, 0.8643, -0.2046, -0.1343, 0.0044),
    float[6](0.0200, -0.5371, 0.8301, -0.1709, -0.1465, 0.0049),
    float[6](0.0195, -0.5239, 0.7944, -0.1367, -0.1587, 0.0054),
    float[6](0.0195, -0.5107, 0.7598, -0.1021, -0.1724, 0.0059),
    float[6](0.0190, -0.4966, 0.7231, -0.0649, -0.1865, 0.0063),
    float[6](0.0186, -0.4819, 0.6846, -0.0288, -0.1997, 0.0068),
    float[6](0.0186, -0.4668, 0.6460, 0.0093, -0.2144, 0.0073),
    float[6](0.0176, -0.4507, 0.6055, 0.0479, -0.2290, 0.0083),
    float[6](0.0171, -0.4370, 0.5693, 0.0859, -0.2446, 0.0088),
    float[6](0.0161, -0.4199, 0.5283, 0.1255, -0.2598, 0.0098),
    float[6](0.0161, -0.4048, 0.4883, 0.1655, -0.2754, 0.0103),
    float[6](0.0151, -0.3887, 0.4497, 0.2041, -0.2910, 0.0107),
    float[6](0.0142, -0.3711, 0.4072, 0.2446, -0.3066, 0.0117),
    float[6](0.0137, -0.3555, 0.3672, 0.2852, -0.3228, 0.0122),
    float[6](0.0132, -0.3394, 0.3262, 0.3262, -0.3394, 0.0132),
    float[6](0.0122, -0.3228, 0.2852, 0.3672, -0.3555, 0.0137),
    float[6](0.0117, -0.3066, 0.2446, 0.4072, -0.3711, 0.0142),
    float[6](0.0107, -0.2910, 0.2041, 0.4497, -0.3887, 0.0151),
    float[6](0.0103, -0.2754, 0.1655, 0.4883, -0.4048, 0.0161),
    float[6](0.0098, -0.2598, 0.1255, 0.5283, -0.4199, 0.0161),
    float[6](0.0088, -0.2446, 0.0859, 0.5693, -0.4370, 0.0171),
    float[6](0.0083, -0.2290, 0.0479, 0.6055, -0.4507, 0.0176),
    float[6](0.0073, -0.2144, 0.0093, 0.6460, -0.4668, 0.0186),
    float[6](0.0068, -0.1997, -0.0288, 0.6846, -0.4819, 0.0186),
    float[6](0.0063, -0.1865, -0.0649, 0.7231, -0.4966, 0.0190),
    float[6](0.0059, -0.1724, -0.1021, 0.7598, -0.5107, 0.0195),
    float[6](0.0054, -0.1587, -0.1367, 0.7944, -0.5239, 0.0195),
    float[6](0.0049, -0.1465, -0.1709, 0.8301, -0.5371, 0.0200),
    float[6](0.0044, -0.1343, -0.2046, 0.8643, -0.5498, 0.0205),
    float[6](0.0039, -0.1226, -0.2368, 0.8975, -0.5620, 0.0200),
    float[6](0.0034, -0.1104, -0.2690, 0.9292, -0.5728, 0.0200),
    float[6](0.0029, -0.1001, -0.2988, 0.9580, -0.5820, 0.0200),
    float[6](0.0024, -0.0898, -0.3286, 0.9893, -0.5928, 0.0200),
    float[6](0.0020, -0.0796, -0.3574, 1.0161, -0.6006, 0.0195),
    float[6](0.0015, -0.0698, -0.3843, 1.0405, -0.6069, 0.0190),
    float[6](0.0015, -0.0615, -0.4102, 1.0659, -0.6138, 0.0181),
    float[6](0.0010, -0.0532, -0.4346, 1.0879, -0.6187, 0.0176),
    float[6](0.0010, -0.0454, -0.4570, 1.1089, -0.6235, 0.0166),
    float[6](0.0005, -0.0386, -0.4790, 1.1274, -0.6265, 0.0156),
    float[6](0.0005, -0.0317, -0.5005, 1.1455, -0.6284, 0.0142),
    float[6](0.0005, -0.0259, -0.5181, 1.1582, -0.6270, 0.0122),
    float[6](0.0005, -0.0195, -0.5352, 1.1699, -0.6265, 0.0112),
    float[6](0.0, -0.0151, -0.5513, 1.1802, -0.6235, 0.0093),
    float[6](0.0, -0.0103, -0.5659, 1.1890, -0.6196, 0.0073),
    float[6](0.0005, -0.0068, -0.5791, 1.1958, -0.6147, 0.0049),
    float[6](0.0, -0.0029, -0.5903, 1.1987, -0.6084, 0.0029));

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
        y += coefScale[phase][i] * pxl[i];
        yUsm += coefUsm[phase][i] * pxl[i];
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
            v += p[i][j] * coefScale[phaseY][i];
        h += v * coefScale[phaseX][j];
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
