#version 450
#extension GL_GOOGLE_include_directive : require
// Auto HDR: an SDR game's picture shown in an HDR swapchain (HDR10 or scRGB), with its highlights expanded towards the
// display's peak brightness, like Windows' Auto HDR. The last pass of an SDR game's effects when autohdr is on: the effects
// before it work on the SDR image as always.
//
// SDR white becomes paper white (autoHdrPaperWhite nits), from light decoded with the gamma SDR games are made for (2.2,
// autoHdrGamma). The brightness Y of a pixel (0 to 1 of SDR white) is expanded to Y + (peak / paperWhite - 1) * Y^p: dark
// and middle tones stay as they were, the brightest parts go up to the peak brightness, the higher p (autoHdrHighlights)
// the fewer. The color is scaled with the brightness, so it keeps its hue and saturation, and nothing goes past the peak.
//
// The left part of the split view, and the image while the effects are off, is the game's own image shown as SDR in the
// HDR swapchain (paper white, no expansion): the comparison the toggle key and the split view are for.

layout(set=0, binding=0) uniform sampler2D processed; // the image after the other effects
layout(set=0, binding=1) uniform sampler2D original;  // the game's image, for the split view
layout(set=1, binding=0) uniform Frame
{
    float splitAt; // 0 to 1 of the width: left of it the original, as SDR; below 0: no split view
} frame;

layout(constant_id = 0) const int   outputEncoding = 2;       // 1 scRGB, 2 HDR10
layout(constant_id = 1) const bool  expand         = true;    // false: SDR as it is, at paper white
layout(constant_id = 2) const float peakNits       = 1000.0;
layout(constant_id = 3) const float paperWhiteNits = 200.0;
layout(constant_id = 4) const float highlights     = 2.75;    // the exponent p
layout(constant_id = 5) const float gamma          = 2.2;
const int colorEncoding = 0; // hdr.h: the input is SDR
#include "hdr.h"

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

void main()
{
    const bool left  = frame.splitAt >= 0.0 && textureCoord.x < frame.splitAt;
    const vec4 color = left ? textureLod(original, textureCoord, 0.0) : textureLod(processed, textureCoord, 0.0);

    // linear BT.709 light, 1.0 = SDR white
    vec3 light = pow(clamp(color.rgb, 0.0, 1.0), vec3(gamma));
    if (expand && !left)
    {
        const float y      = dot(light, vec3(0.2126, 0.7152, 0.0722));
        const float most   = max(peakNits / paperWhiteNits, 1.0);
        const float target = y + (most - 1.0) * pow(y, highlights);
        light *= y > 1e-6 ? target / y : 1.0;
    }
    const vec3 nits = light * paperWhiteNits;

    vec3 result;
    if (outputEncoding == 1)
        result = nits / 80.0; // scRGB: 1.0 is 80 nits
    else
        result = pqEncode(max((nits * bt709To2020) / 10000.0, vec3(0.0)));
    fragColor = vec4(result, color.a);
}
