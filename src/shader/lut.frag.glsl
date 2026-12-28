#version 450
#extension GL_GOOGLE_include_directive : require
// A 3D LUT, applied to the gamma encoded image, and for HDR to the HDR10 signal (see hdr.h): HDR LUTs with PQ input
//
// The LUT is interpolated in the shader, in full float precision: the texture units of many GPUs interpolate with only
// 8 bits for the position between texels, which makes steps (banding) in smooth gradients through a steep LUT.
// Tetrahedral interpolation (4 texels, what color grading tools use) by default, trilinear (8 texels) if asked for.
// The result is dithered to the swapchain's steps, which keeps a gradient smooth where the LUT's output falls between
// two of them.

layout(set=0, binding=0) uniform sampler2D img;
layout(set=1, binding=0) uniform sampler3D lut;

//Only works with cubes not with cuboids
layout(constant_id = 0) const int lutSize = 32;
layout(constant_id = 1) const int flipGB = 0;
layout(constant_id = 2) const int colorEncoding = 0;
layout(constant_id = 3) const int ditherBits = 0;    // the swapchain's bits per channel, 0 for none (float images)
layout(constant_id = 4) const int tetrahedral = 1;   // 0 trilinear
layout(constant_id = 5) const float strength = 1.0;  // 0 .. 1: how much of the LUT's change is applied (lutStrength)
#include "hdr.h"

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

#define textureLod0(img, coord) textureLod(img, coord, 0.0f)

vec3 texel(ivec3 position)
{
    return texelFetch(lut, position, 0).rgb;
}

vec3 lookup(vec3 color)
{
    float last = float(lutSize - 1);
    vec3  position = clamp(color, 0.0, 1.0) * last;
    vec3  base     = min(floor(position), vec3(last - 1.0)); // the cell, its far corner is base + 1
    vec3  f        = position - base;
    ivec3 b        = ivec3(base);

    vec3 c000 = texel(b);
    vec3 c111 = texel(b + ivec3(1, 1, 1));
    if (tetrahedral == 0)
    {
        vec3 c100 = texel(b + ivec3(1, 0, 0));
        vec3 c010 = texel(b + ivec3(0, 1, 0));
        vec3 c110 = texel(b + ivec3(1, 1, 0));
        vec3 c001 = texel(b + ivec3(0, 0, 1));
        vec3 c101 = texel(b + ivec3(1, 0, 1));
        vec3 c011 = texel(b + ivec3(0, 1, 1));
        vec3 near = mix(mix(c000, c100, f.r), mix(c010, c110, f.r), f.g);
        vec3 far  = mix(mix(c001, c101, f.r), mix(c011, c111, f.r), f.g);
        return mix(near, far, f.b);
    }

    // the tetrahedron of the cell that holds the position, from the order of its coordinates in the cell
    if (f.r >= f.g)
    {
        if (f.g >= f.b)
            return (1.0 - f.r) * c000 + (f.r - f.g) * texel(b + ivec3(1, 0, 0)) + (f.g - f.b) * texel(b + ivec3(1, 1, 0)) + f.b * c111;
        if (f.r >= f.b)
            return (1.0 - f.r) * c000 + (f.r - f.b) * texel(b + ivec3(1, 0, 0)) + (f.b - f.g) * texel(b + ivec3(1, 0, 1)) + f.g * c111;
        return (1.0 - f.b) * c000 + (f.b - f.r) * texel(b + ivec3(0, 0, 1)) + (f.r - f.g) * texel(b + ivec3(1, 0, 1)) + f.g * c111;
    }
    if (f.b > f.g)
        return (1.0 - f.b) * c000 + (f.b - f.g) * texel(b + ivec3(0, 0, 1)) + (f.g - f.r) * texel(b + ivec3(0, 1, 1)) + f.r * c111;
    if (f.b > f.r)
        return (1.0 - f.g) * c000 + (f.g - f.b) * texel(b + ivec3(0, 1, 0)) + (f.b - f.r) * texel(b + ivec3(0, 1, 1)) + f.r * c111;
    return (1.0 - f.g) * c000 + (f.g - f.r) * texel(b + ivec3(0, 1, 0)) + (f.r - f.b) * texel(b + ivec3(1, 1, 0)) + f.b * c111;
}

float hash(vec2 p)
{
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

// triangular noise of up to one step around the value, the same for every frame; none at 0 and 1, so that black and
// white stay as they are
vec3 dither(vec3 color)
{
    float steps = exp2(float(ditherBits)) - 1.0;
    vec2  p     = gl_FragCoord.xy;
    vec3  noise = vec3(hash(p) + hash(p + vec2(17.3, 41.9)), hash(p + vec2(83.1, 5.7)) + hash(p + vec2(29.9, 61.3)),
                      hash(p + vec2(47.5, 97.1)) + hash(p + vec2(71.7, 13.9))) - 1.0;
    vec3  room  = clamp(min(color, 1.0 - color) * steps, 0.0, 1.0);
    return color + noise * room / steps;
}

void main()
{
    vec4 original = toSignal(textureLod0(img, textureCoord));
    vec4       color    = original;
    if(flipGB != 0)
    {
        color = color.rbga;
    }

    vec3 graded = mix(original.rgb, lookup(color.rgb), strength);
    if (ditherBits > 0)
    {
        graded = dither(clamp(graded, 0.0, 1.0));
    }
    fragColor = vec4(fromSignal(graded), color.a);
}
