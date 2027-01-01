/**
 * Deband shader by haasn
 * https://github.com/haasn/gentoo-conf/blob/xor/home/nand/.mpv/shaders/deband-pre.glsl
 *
 * Copyright (c) 2015 Niklas Haas
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * Modified and optimized for ReShade by JPulowski
 * https://reshade.me/forum/shader-presentation/768-deband
 *
 * Do not distribute without giving credit to the original author(s).
 *
 * vkPost: the banding detection of Deband.fx 3.1 (crosire/reshade-shaders, by JPulowski: a modified standard deviation
 * and the Weber ratio of the samples around a pixel), with a soft decision instead of an on/off one (no visible border
 * where debanding starts), several rings of samples for wide bands, a random number per pixel position (no pattern),
 * and dithering of only the pixels that were changed, at the bits of the swapchain.
 */
#version 450
#extension GL_GOOGLE_include_directive : require

layout(set=0, binding=0) uniform sampler2D img;

layout(constant_id = 0) const float screenWidth  = 1920;
layout(constant_id = 1) const float screenHeight = 1080;
// how much the samples around a pixel may differ from it (their standard deviation) for it to be in a flat area with
// bands, in steps of 8 bits (1/255 of the range)
layout(constant_id = 2) const float threshold  = 2.0;
// the Weber ratio limit: how much the samples may differ relative to their brightness
layout(constant_id = 3) const float weberLimit = 0.05;
// the farthest a sample is, in pixels: wider bands need more
layout(constant_id = 4) const float range      = 16.0;
// rings of samples, each farther out (1 .. 4)
layout(constant_id = 5) const int   iterations = 2;
layout(constant_id = 6) const int   colorEncoding = 0;
layout(constant_id = 7) const int   ditherBits = 8; // of the swapchain: 8, or 10 for 10-bit and HDR
#include "hdr.h"

layout(location = 0) in vec2 texcoord;
layout(location = 0) out vec4 fragColor;

// a hash of a pixel position: uniform in [0, 1), no pattern (Deband.fx's hash of the texture coordinate repeated in the
// top left corner)
float hash(uvec3 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return float(v.x) * (1.0 / 4294967296.0);
}

// 1 well below the limit, 0 from it on, smooth in between. Nothing is below a limit of 0 (smoothstep between two equal
// edges is undefined: not a number on most drivers, a black or white screen)
vec3 below(float limit, vec3 value)
{
    return limit > 0.0 ? 1.0 - smoothstep(vec3(0.5 * limit), vec3(limit), value) : vec3(0.0);
}

vec3 sampleAt(vec2 coord)
{
    return toSignal(textureLod(img, coord, 0.0).rgb);
}

void main()
{
    vec4  original = textureLod(img, texcoord, 0.0);
    vec3  ori      = toSignal(original.rgb);
    uvec2 pixel    = uvec2(gl_FragCoord.xy);
    vec2  texel    = vec2(1.0 / screenWidth, 1.0 / screenHeight);
    float t1       = threshold / 255.0;

    vec3 result  = ori;
    vec3 changed = vec3(0.0);
    for (int i = 1; i <= iterations; i++)
    {
        // a random direction, and a distance in the ring of this iteration
        float angle = hash(uvec3(pixel, uint(i) * 2u)) * 6.2831853;
        float dist  = range * (float(i) - hash(uvec3(pixel, uint(i) * 2u + 1u))) / float(iterations);
        vec2  o     = vec2(cos(angle), sin(angle)) * max(dist, 1.0) * texel;

        // samples at quarter turns around the pixel
        vec3 ref[4];
        ref[0] = sampleAt(texcoord + o);
        ref[1] = sampleAt(texcoord - o);
        ref[2] = sampleAt(texcoord + vec2(-o.y, o.x));
        ref[3] = sampleAt(texcoord + vec2(o.y, -o.x));

        // the Weber ratio: the mean deviation of the five relative to their brightness (at least 10%, so that dark
        // gradients, where banding shows the most, still count as flat)
        vec3 mean = (result + ref[0] + ref[1] + ref[2] + ref[3]) * 0.2;
        vec3       k    = abs(result - mean);
        for (int j = 0; j < 4; j++)
            k += abs(ref[j] - mean);
        k = k * 0.2 / max(mean, vec3(0.1));

        // the standard deviation of the samples from the pixel
        vec3 sd = vec3(0.0);
        for (int j = 0; j < 4; j++)
            sd += (ref[j] - result) * (ref[j] - result);
        sd = sqrt(sd * 0.25);

        // 1 well within the limits, 0 beyond them, smooth in between
        vec3 flatness = below(t1, sd) * below(weberLimit, k);
        vec3 average  = (ref[0] + ref[1] + ref[2] + ref[3]) * 0.25;
        result  = mix(result, average, flatness);
        changed = max(changed, flatness);
    }

    // dithering of the changed pixels to the steps of the swapchain: the result has finer steps than it can show, and
    // dithering turns them into a fine noise instead of new bands. Triangular noise of two steps, a different one for
    // each channel.
    float step = 1.0 / (exp2(float(ditherBits)) - 1.0);
    vec3  noise = vec3(hash(uvec3(pixel, 16u)) + hash(uvec3(pixel, 17u)),
                             hash(uvec3(pixel, 18u)) + hash(uvec3(pixel, 19u)),
                             hash(uvec3(pixel, 20u)) + hash(uvec3(pixel, 21u))) - 1.0;
    // float images (scRGB) have finer steps than the 10 bits of the signal: less noise is enough there
    result += noise * step * changed * (colorEncoding == 1 ? 0.5 : 1.0);

    fragColor = vec4(fromSignal(result), original.a);
}
