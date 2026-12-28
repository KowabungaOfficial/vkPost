#version 450
#extension  GL_GOOGLE_include_directive : require

layout(set=0, binding=0) uniform sampler2D img;

layout (constant_id = 0) const float fxaaQualitySubpix = 0.75;
layout (constant_id = 1) const float fxaaQualityEdgeThreshold = 0.125;
layout (constant_id = 2) const float fxaaQualityEdgeThresholdMin = 0.0312;
layout (constant_id = 3) const float screenWidth = 1920;
layout (constant_id = 4) const float screenHeight = 1080;
layout (constant_id = 5) const int colorEncoding = 0;
#include "hdr.h"

// FXAA works on the signal of hdr.h; gathering only the green channels can't convert colors
// the luma FXAA finds edges with, in alpha: of all three channels (FXAA_GREEN_AS_LUMA misses edges between colors of
// the same green, like red on blue)
vec4 withLuma(vec4 color)
{
    vec3 signal = toSignal(color.rgb);
    return vec4(signal, dot(signal, vec3(0.299, 0.587, 0.114)));
}
#define FxaaTexTop(t, p) withLuma(textureLod(t, p, 0.0))
#define FxaaTexOff(t, p, o, r) withLuma(textureLodOffset(t, p, 0.0, o))
#define FXAA_GATHER4_ALPHA 0
#define FXAA_QUALITY_PRESET 39
#define FXAA_GLSL_130 1
#define FXAA_PC 1
#define FXAA_GREEN_AS_LUMA 0
#include "fxaa3_11.h"

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

void main()
{
    vec2 size = vec2(screenWidth,screenHeight);
    vec2 fxaaQualityRcpFrame = vec2(1.0)/size;
    
    vec4 zero = vec4(0.0);
    
    // FXAA returns the luma in alpha: the image's alpha stays
    float alpha = textureLod(img, textureCoord, 0.0).a;
    fragColor = vec4(fromSignal(FxaaPixelShader(textureCoord, zero, img, img, img, fxaaQualityRcpFrame, zero, zero, zero, fxaaQualitySubpix, fxaaQualityEdgeThreshold, fxaaQualityEdgeThresholdMin, 8.0, 0.125, 0.05, zero).rgb), alpha);
}
