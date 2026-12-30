#version 450
// Upscaling with EASU (Edge Adaptive Spatial Upsampling), the upscaler of AMD FidelityFX Super Resolution 1: a 12-tap
// Lanczos-like filter that is stretched along the edges it finds and limited to the colors of the 4 nearest pixels, so
// it doesn't ring. The float path of ffx_fsr1.h (FidelityFX SDK), as a fragment shader: each output pixel is one EASU
// call. The constants are ffxFsrPopulateEasuConstants' for the whole image (computed by vkPost, see effect_upscale.cpp).
//
// Based on ffx_fsr1.h of the FidelityFX SDK:
// Copyright (C) 2026 Advanced Micro Devices, Inc.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and /or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions :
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

layout(set = 0, binding = 0) uniform sampler2D img;

layout(constant_id = 0) const float con0x = 1.0;
layout(constant_id = 1) const float con0y = 1.0;
layout(constant_id = 2) const float con0z = 0.0;
layout(constant_id = 3) const float con0w = 0.0;
layout(constant_id = 4) const float con1x = 1.0;
layout(constant_id = 5) const float con1y = 1.0;
layout(constant_id = 6) const float con1z = 1.0;
layout(constant_id = 7) const float con1w = -1.0;
layout(constant_id = 8) const float con2x = -1.0;
layout(constant_id = 9) const float con2y = 2.0;
layout(constant_id = 10) const float con2z = 1.0;
layout(constant_id = 11) const float con2w = 2.0;
layout(constant_id = 12) const float con3x = 0.0;
layout(constant_id = 13) const float con3y = 4.0;

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

vec4 easuR(vec2 p) { return textureGather(img, p, 0); }
vec4 easuG(vec2 p) { return textureGather(img, p, 1); }
vec4 easuB(vec2 p) { return textureGather(img, p, 2); }

void easuTap(inout vec3 aC, inout float aW, vec2 off, vec2 dir, vec2 len, float lob, float clp, vec3 c)
{
    vec2 v;
    v.x     = (off.x * dir.x) + (off.y * dir.y);
    v.y     = (off.x * (-dir.y)) + (off.y * dir.x);
    v       = v * len;
    float d2 = min(v.x * v.x + v.y * v.y, clp);
    float wB = (2.0 / 5.0) * d2 - 1.0;
    float wA = lob * d2 - 1.0;
    wB *= wB;
    wA *= wA;
    wB      = (25.0 / 16.0) * wB - (25.0 / 16.0 - 1.0);
    float w = wB * wA;
    aC += c * w;
    aW += w;
}

void easuSet(inout vec2 dir, inout float len, vec2 pp, bool biS, bool biT, bool biU, bool biV, float lA, float lB, float lC, float lD, float lE)
{
    float w = 0.0;
    if (biS)
        w = (1.0 - pp.x) * (1.0 - pp.y);
    if (biT)
        w = pp.x * (1.0 - pp.y);
    if (biU)
        w = (1.0 - pp.x) * pp.y;
    if (biV)
        w = pp.x * pp.y;
    float dc   = lD - lC;
    float cb   = lC - lB;
    float lenX = max(abs(dc), abs(cb));
    lenX       = 1.0 / max(lenX, 1e-8);
    float dirX = lD - lB;
    dir.x += dirX * w;
    lenX = clamp(abs(dirX) * lenX, 0.0, 1.0);
    lenX *= lenX;
    len += lenX * w;
    float ec   = lE - lC;
    float ca   = lC - lA;
    float lenY = max(abs(ec), abs(ca));
    lenY       = 1.0 / max(lenY, 1e-8);
    float dirY = lE - lA;
    dir.y += dirY * w;
    lenY = clamp(abs(dirY) * lenY, 0.0, 1.0);
    lenY *= lenY;
    len += lenY * w;
}

void main()
{
    vec2 ip = floor(gl_FragCoord.xy);
    vec2 pp = ip * vec2(con0x, con0y) + vec2(con0z, con0w);
    vec2 fp = floor(pp);
    pp -= fp;
    vec2 p0 = fp * vec2(con1x, con1y) + vec2(con1z, con1w);
    vec2 p1 = p0 + vec2(con2x, con2y);
    vec2 p2 = p0 + vec2(con2z, con2w);
    vec2 p3 = p0 + vec2(con3x, con3y);
    vec4 bczzR = easuR(p0);
    vec4 bczzG = easuG(p0);
    vec4 bczzB = easuB(p0);
    vec4 ijfeR = easuR(p1);
    vec4 ijfeG = easuG(p1);
    vec4 ijfeB = easuB(p1);
    vec4 klhgR = easuR(p2);
    vec4 klhgG = easuG(p2);
    vec4 klhgB = easuB(p2);
    vec4 zzonR = easuR(p3);
    vec4 zzonG = easuG(p3);
    vec4 zzonB = easuB(p3);
    // luma times 2
    vec4 bczzL = bczzB * 0.5 + (bczzR * 0.5 + bczzG);
    vec4 ijfeL = ijfeB * 0.5 + (ijfeR * 0.5 + ijfeG);
    vec4 klhgL = klhgB * 0.5 + (klhgR * 0.5 + klhgG);
    vec4 zzonL = zzonB * 0.5 + (zzonR * 0.5 + zzonG);
    float bL = bczzL.x;
    float cL = bczzL.y;
    float iL = ijfeL.x;
    float jL = ijfeL.y;
    float fL = ijfeL.z;
    float eL = ijfeL.w;
    float kL = klhgL.x;
    float lL = klhgL.y;
    float hL = klhgL.z;
    float gL = klhgL.w;
    float oL = zzonL.z;
    float nL = zzonL.w;
    // the direction and length of the edge, from the 4 nearest pixels' neighborhoods
    vec2  dir = vec2(0.0);
    float len = 0.0;
    easuSet(dir, len, pp, true, false, false, false, bL, eL, fL, gL, jL);
    easuSet(dir, len, pp, false, true, false, false, cL, fL, gL, hL, kL);
    easuSet(dir, len, pp, false, false, true, false, fL, iL, jL, kL, nL);
    easuSet(dir, len, pp, false, false, false, true, gL, jL, kL, lL, oL);
    vec2  dir2 = dir * dir;
    float dirR = dir2.x + dir2.y;
    bool  zro  = dirR < (1.0 / 32768.0);
    dirR       = inversesqrt(max(dirR, 1e-12));
    dirR       = zro ? 1.0 : dirR;
    dir.x      = zro ? 1.0 : dir.x;
    dir *= vec2(dirR);
    len = len * 0.5;
    len *= len;
    float stretch = (dir.x * dir.x + dir.y * dir.y) / max(max(abs(dir.x), abs(dir.y)), 1e-8);
    vec2  len2    = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob     = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    float clp     = 1.0 / lob;
    // the filter's result is limited to the colors of the 4 nearest pixels
    vec3 min4 = min(min(min(vec3(ijfeR.z, ijfeG.z, ijfeB.z), vec3(klhgR.w, klhgG.w, klhgB.w)), vec3(ijfeR.y, ijfeG.y, ijfeB.y)),
                    vec3(klhgR.x, klhgG.x, klhgB.x));
    vec3 max4 = max(max(max(vec3(ijfeR.z, ijfeG.z, ijfeB.z), vec3(klhgR.w, klhgG.w, klhgB.w)), vec3(ijfeR.y, ijfeG.y, ijfeB.y)),
                    vec3(klhgR.x, klhgG.x, klhgB.x));
    vec3  aC = vec3(0.0);
    float aW = 0.0;
    easuTap(aC, aW, vec2(0.0, -1.0) - pp, dir, len2, lob, clp, vec3(bczzR.x, bczzG.x, bczzB.x)); // b
    easuTap(aC, aW, vec2(1.0, -1.0) - pp, dir, len2, lob, clp, vec3(bczzR.y, bczzG.y, bczzB.y)); // c
    easuTap(aC, aW, vec2(-1.0, 1.0) - pp, dir, len2, lob, clp, vec3(ijfeR.x, ijfeG.x, ijfeB.x)); // i
    easuTap(aC, aW, vec2(0.0, 1.0) - pp, dir, len2, lob, clp, vec3(ijfeR.y, ijfeG.y, ijfeB.y));  // j
    easuTap(aC, aW, vec2(0.0, 0.0) - pp, dir, len2, lob, clp, vec3(ijfeR.z, ijfeG.z, ijfeB.z));  // f
    easuTap(aC, aW, vec2(-1.0, 0.0) - pp, dir, len2, lob, clp, vec3(ijfeR.w, ijfeG.w, ijfeB.w)); // e
    easuTap(aC, aW, vec2(1.0, 1.0) - pp, dir, len2, lob, clp, vec3(klhgR.x, klhgG.x, klhgB.x));  // k
    easuTap(aC, aW, vec2(2.0, 1.0) - pp, dir, len2, lob, clp, vec3(klhgR.y, klhgG.y, klhgB.y));  // l
    easuTap(aC, aW, vec2(2.0, 0.0) - pp, dir, len2, lob, clp, vec3(klhgR.z, klhgG.z, klhgB.z));  // h
    easuTap(aC, aW, vec2(1.0, 0.0) - pp, dir, len2, lob, clp, vec3(klhgR.w, klhgG.w, klhgB.w));  // g
    easuTap(aC, aW, vec2(1.0, 2.0) - pp, dir, len2, lob, clp, vec3(zzonR.z, zzonG.z, zzonB.z));  // o
    easuTap(aC, aW, vec2(0.0, 2.0) - pp, dir, len2, lob, clp, vec3(zzonR.w, zzonG.w, zzonB.w));  // n
    fragColor = vec4(min(max4, max(min4, aC / aW)), textureLod(img, textureCoord, 0.0).a);
}
