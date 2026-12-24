#version 450
#extension  GL_GOOGLE_include_directive : require

layout(set = 0, binding = 0) uniform sampler2D colorImg;

layout(location = 0) out vec4 fragColor;
layout(location = 0) in vec2 textureCoord;
layout(location = 1) in vec4[3] offsets;

#include "smaa_settings.h"
// edges are found in the signal of hdr.h (the blending afterwards mixes the image's own colors)
layout(constant_id = 14) const int colorEncoding = 0;
#include "hdr.h"
#define SMAASamplePoint(tex, coord) toSignal(texture(tex, coord))
#define SMAA_INCLUDE_VS 0
#define SMAA_INCLUDE_PS 1
#include "smaa.h"

void main()
{
    fragColor = vec4(SMAAColorEdgeDetectionPS(textureCoord, offsets, colorImg), 0.0, 0.0);
}

