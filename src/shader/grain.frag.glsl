#version 450
#extension GL_GOOGLE_include_directive : require
// Film grain: noise that changes every frame, strongest in the mid tones like the grain of film, and weaker in the
// shadows and highlights. On the gamma encoded image, and on the HDR10 signal for HDR (see hdr.h), so that it looks the
// same in both.

layout(set=0, binding=0) uniform sampler2D img;
// the frame, written for every frame
layout(set=1, binding=0) uniform Frame
{
    uint frameCount;
} frame;

layout(constant_id = 0) const float intensity = 0.25;  // 0 .. 1
layout(constant_id = 1) const float grainSize = 1.5;   // the size of a grain in pixels, 1 .. 4
layout(constant_id = 2) const bool  colored   = false; // a noise of its own for each color channel
layout(constant_id = 3) const int   colorEncoding = 0;
#include "hdr.h"

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

// a hash of an integer position and frame: uniform in [0, 1)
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

// noise with grains of grainSize pixels: the hashes of a grid of that size, interpolated smoothly; about gaussian with
// a mean of 0 (two hashes added)
float grain(vec2 pixel, uint channel)
{
    vec2  p = pixel / grainSize;
    vec2  i = floor(p);
    vec2  t = p - i;
    t = t * t * (3.0 - 2.0 * t);
    uint  z = frame.frameCount * 4u + channel;
    uvec2 c = uvec2(ivec2(i) + 65536);
    float n00 = hash(uvec3(c, z)) + hash(uvec3(c, z + 1024u));
    float n10 = hash(uvec3(c + uvec2(1, 0), z)) + hash(uvec3(c + uvec2(1, 0), z + 1024u));
    float n01 = hash(uvec3(c + uvec2(0, 1), z)) + hash(uvec3(c + uvec2(0, 1), z + 1024u));
    float n11 = hash(uvec3(c + uvec2(1, 1), z)) + hash(uvec3(c + uvec2(1, 1), z + 1024u));
    return mix(mix(n00, n10, t.x), mix(n01, n11, t.x), t.y) - 1.0;
}

void main()
{
    vec4 color  = textureLod(img, textureCoord, 0.0);
    vec3 signal = toSignal(color.rgb);
    vec2 pixel  = gl_FragCoord.xy;

    // mid tones get the most grain: 1 at the middle of the signal, 0 at black and at its top
    float luma   = clamp(dot(signal, vec3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
    float amount = intensity * 0.12 * (1.0 - pow(abs(2.0 * luma - 1.0), 2.0));

    vec3 noise = colored ? vec3(grain(pixel, 0u), grain(pixel, 1u), grain(pixel, 2u)) : vec3(grain(pixel, 0u));
    fragColor  = vec4(fromSignal(signal + noise * amount), color.a);
}
