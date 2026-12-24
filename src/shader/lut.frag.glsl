#version 450
#extension GL_GOOGLE_include_directive : require
// A 3D LUT, applied to the gamma encoded image, and for HDR to the HDR10 signal (see hdr.h): HDR LUTs with PQ input

layout(set=0, binding=0) uniform sampler2D img;
layout(set=1, binding=0) uniform sampler3D lut;

//Only works with cubes not with cuboids
layout(constant_id = 0) const int lutSize = 32;
layout(constant_id = 1) const int flipGB = 0;
layout(constant_id = 2) const int colorEncoding = 0;
#include "hdr.h"

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

#define textureLod0Offset(img, coord, offset) textureLodOffset(img, coord, 0.0f, offset)
#define textureLod0(img, coord) textureLod(img, coord, 0.0f)

void main()
{
    vec4 color = toSignal(textureLod0(img, textureCoord));
    if(flipGB != 0)
    {
        color = color.rbga;
    }

    //see https://developer.nvidia.com/gpugems/GPUGems2/gpugems2_chapter24.html
    vec3 scale = (vec3(lutSize) - 1.0) / vec3(lutSize);
    vec3 offset = 1.0 / (2.0 * vec3(lutSize));

    vec3 graded = textureLod0(lut, scale * clamp(color.rgb, 0.0, 1.0) + offset).rgb;
    fragColor = vec4(fromSignal(graded), color.a);
}
