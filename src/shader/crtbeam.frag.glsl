#version 450
#extension GL_GOOGLE_include_directive : require
// One subframe of vkPost's CRT beam simulator (crtBeam = on): a game frame is shown as `subframes` frames of a high
// refresh rate screen, and like the beam of a CRT, a band of rows that moves down from one subframe to the next lights
// up the picture, which then fades. That gives the sharp motion of a CRT (each row is lit for a short time) without the
// flicker of black frame insertion and without losing brightness: a dark pixel is lit in one subframe, a bright one in
// as many as it needs. In linear light, a pixel of brightness L is lit L * subframes in total, fully in the subframes
// right after the beam passed its row and partly in the last one; the light of a row is spread over the two schedules
// of the bands next to it, so the band moves smoothly instead of in steps.
//
// Part of vkPost, zlib license (see LICENSE).

layout(set = 0, binding = 0) uniform sampler2D img;

layout(constant_id = 0) const int   subframe  = 0; // this one, 0 is shown first
layout(constant_id = 1) const int   subframes = 2;
layout(constant_id = 2) const float gamma     = 2.2;  // of an SDR picture
layout(constant_id = 3) const int   colorEncoding = 0;
layout(constant_id = 4) const bool  pq            = false; // the signal is HDR10's (PQ), not gamma encoded SDR
#include "hdr.h"

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

void main()
{
    const vec4 color  = texture(img, textureCoord);
    const vec3 signal = toSignal(color.rgb);
    const bool hdr    = pq || colorEncoding == 1;
    vec3       light  = hdr ? pqDecode(max(signal, vec3(0.0))) : pow(clamp(signal, 0.0, 1.0), vec3(gamma));

    const float n = float(subframes);
    // the subframes since the beam passed this row (0 to n), its whole part is the schedule, its fraction the blend
    // with the next one
    const float since = mod(float(subframe) - textureCoord.y * n, n);
    const float first = floor(since);
    const float next  = mod(first + 1.0, n);
    const float blend = since - first;
    const vec3  fill  = clamp(light, 0.0, 1.0) * n;
    const vec3  lit   = mix(clamp(fill - first, 0.0, 1.0), clamp(fill - next, 0.0, 1.0), blend);

    const vec3 shown = hdr ? pqEncode(lit) : pow(lit, vec3(1.0 / gamma));
    fragColor        = vec4(fromSignal(shown), color.a);
}
