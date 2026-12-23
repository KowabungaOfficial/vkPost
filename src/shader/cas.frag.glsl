// LICENSE
// =======
// Copyright (c) 2017-2019 Advanced Micro Devices, Inc. All rights reserved.
// -------
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation
// files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy,
// modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following conditions:
// -------
// The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
// Software.
// -------
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
// WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
// ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE
#version 450

// AMD FidelityFX Contrast Adaptive Sharpening (CAS), as in ffx_cas.h without upscaling, with additions by vkPost:
// sharpening stronger than CAS allows, noise and film grain detection, luma-only sharpening, a halo limit and
// HDR (float) swapchains. With the additions at their defaults the result is the same as plain CAS.

layout(set=0, binding=0) uniform sampler2D img;

// CAS sharpness: 0.0 to 1.0 as in AMD's CAS, below 0 gentler, above 1 the change CAS makes at 1.0 is amplified
layout (constant_id = 0) const float sharpness = 0.4;
// 0.0 to 1.0: no sharpening of differences at the level of noise and film grain (0.15 of the full range at 1.0)
layout (constant_id = 1) const float denoise = 0.0;
// sharpen the brightness only: no color fringes, no change of saturation at edges
layout (constant_id = 2) const bool lumaOnly = false;
// 0.0 to 1.0: how much a pixel may overshoot the range of its 3x3 neighborhood; 1.0 none at all (no halos)
layout (constant_id = 3) const float antiHalo = 0.0;
// float swapchain (scRGB HDR, linear): values above 1.0 are highlights, never clipped
layout (constant_id = 4) const bool hdr = false;

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

#define textureLod0Offset(img, coord, offset) textureLodOffset(img, coord, 0.0f, offset)
#define textureLod0(img, coord) textureLod(img, coord, 0.0f)

const vec3 lumaWeights = vec3(0.2126, 0.7152, 0.0722);

void main()
{
    // fetch a 3x3 neighborhood around the pixel 'e',
    //  a b c
    //  d(e)f
    //  g h i
    vec4 inputColor = textureLod0(img, textureCoord);
    float alpha = inputColor.a;

    vec3 a = textureLod0Offset(img, textureCoord, ivec2(-1,-1)).rgb;
    vec3 b = textureLod0Offset(img, textureCoord, ivec2( 0,-1)).rgb;
    vec3 c = textureLod0Offset(img, textureCoord, ivec2( 1,-1)).rgb;
    vec3 d = textureLod0Offset(img, textureCoord, ivec2(-1, 0)).rgb;
    vec3 e = inputColor.rgb;
    vec3 f = textureLod0Offset(img, textureCoord, ivec2( 1, 0)).rgb;
    vec3 g = textureLod0Offset(img, textureCoord, ivec2(-1, 1)).rgb;
    vec3 h = textureLod0Offset(img, textureCoord, ivec2( 0, 1)).rgb;
    vec3 i = textureLod0Offset(img, textureCoord, ivec2( 1, 1)).rgb;

    // CAS works on values from 0 to 1 and doesn't sharpen near 1.0, where SDR clips. scRGB HDR is linear light
    // without that limit: the neighborhood is scaled so its brightest value is 0.5. Then CAS adapts to the contrast
    // ratio everywhere, highlights are sharpened like everything else and nothing is clipped.
    float scale = 1.0;
    if (hdr)
    {
        vec3 mx = max(max(max(max(a, b), max(c, d)), max(max(e, f), max(g, h))), i);
        scale = max(2.0 * max(max(mx.r, mx.g), mx.b), 1.0 / 65536.0);
        float rcpScale = 1.0 / scale;
        a *= rcpScale; b *= rcpScale; c *= rcpScale; d *= rcpScale; e *= rcpScale;
        f *= rcpScale; g *= rcpScale; h *= rcpScale; i *= rcpScale;
    }

    // Soft min and max.
    //  a b c             b
    //  d e f * 0.5  +  d e f * 0.5
    //  g h i             h
    // These are 2.0x bigger (factored out the extra multiply).

    vec3 mnRGB  = min(min(min(d,e),min(f,b)),h);
    vec3 mnRGB2 = min(min(min(mnRGB,a),min(g,c)),i);
    mnRGB += mnRGB2;

    vec3 mxRGB  = max(max(max(d,e),max(f,b)),h);
    vec3 mxRGB2 = max(max(max(mxRGB,a),max(g,c)),i);
    mxRGB += mxRGB2;

    // Smooth minimum distance to signal limit divided by smooth max.
    // In black areas the max is 0: guard the division, 0/0 and inversesqrt(0) are undefined in GLSL.
    vec3 ampRGB = clamp(min(mnRGB, 2.0 - mxRGB) / max(mxRGB, vec3(1.0 / 65536.0)), 0.0, 1.0);

    // Shaping amount of sharpening.
    ampRGB = sqrt(ampRGB);
    float peak = 8.0 - 3.0 * min(sharpness, 1.0);
    vec3 wRGB = -ampRGB / peak;
    vec3 rcpWeightRGB = vec3(1) / (1.0 + 4.0 * wRGB);

    //                          0 w 0
    //  Filter shape:           w 1 w
    //                          0 w 0

    vec3 window = (b + d) + (f + h);
    vec3 casColor = (window * wRGB + e) * rcpWeightRGB;

    // what sharpening changes, amplified above sharpness 1.0
    vec3 delta = (casColor - e) * max(sharpness, 1.0);

    if (denoise > 0.0)
    {
        // Like the threshold of an unsharp mask: differences smaller than the noise level aren't sharpened, so film
        // grain, noise and dithering stay as they are while edges are sharpened. denoise 1.0 is a noise level of 15%,
        // with a soft knee from half to one and a half times that.
        float localRange = dot(mxRGB2 - mnRGB2, lumaWeights);
        float threshold  = denoise * 0.15;
        delta *= smoothstep(0.5 * threshold, 1.5 * threshold, localRange);
    }

    if (lumaOnly)
    {
        // the same change for every channel: brightness changes, colors stay as they are
        delta = vec3(dot(delta, lumaWeights));
    }

    vec3 outColor = e + delta;

    if (antiHalo > 0.0)
    {
        // keep the result within (or close to) the range of the 3x3 neighborhood: overshoot is what shows as halos
        vec3 lo = mnRGB2;
        vec3 hi = mxRGB2;
        vec3 margin = (1.0 - antiHalo) * 0.5 * (hi - lo);
        outColor = clamp(outColor, lo - margin, hi + margin);
    }

    if (hdr)
    {
        // negative values are colors outside of sRGB in scRGB, keep them
        outColor = clamp(outColor, min(e, vec3(0.0)), vec3(1.0)) * scale;
    }
    else
    {
        outColor = clamp(outColor, 0.0, 1.0);
    }

    fragColor = vec4(outColor, alpha);
}
