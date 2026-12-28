#version 450
// The simple upscalers of vkPost's upscaling (upscale = bilinear, sharp, integer), from the image the game rendered at
// inputWidth x inputHeight to the window's outputWidth x outputHeight:
// - bilinear: plain bilinear filtering
// - sharp: sharp bilinear for pixel art: each source pixel is a sharp square, only the edges between them are blended
//   (as wide as one output pixel), so non-integer factors don't make some pixels wider than others
// - integer: the largest integer factor that fits, centered, with black borders: exact pixels

layout(set = 0, binding = 0) uniform sampler2D img;

layout(constant_id = 0) const int   mode         = 0; // 0 bilinear, 1 sharp, 2 integer
layout(constant_id = 1) const float inputWidth   = 1.0;
layout(constant_id = 2) const float inputHeight  = 1.0;
layout(constant_id = 3) const float outputWidth  = 1.0;
layout(constant_id = 4) const float outputHeight = 1.0;

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

void main()
{
    vec2 inputSize  = vec2(inputWidth, inputHeight);
    vec2 outputSize = vec2(outputWidth, outputHeight);
    vec2 uv         = gl_FragCoord.xy / outputSize;
    if (mode == 2)
    {
        float factor = max(1.0, floor(min(outputWidth / inputWidth, outputHeight / inputHeight)));
        vec2  size   = inputSize * factor;
        vec2  origin = floor((outputSize - size) * 0.5);
        vec2  p      = floor(gl_FragCoord.xy) - origin;
        if (any(lessThan(p, vec2(0.0))) || any(greaterThanEqual(p, size)))
        {
            fragColor = vec4(0.0, 0.0, 0.0, 1.0);
            return;
        }
        fragColor = vec4(texelFetch(img, ivec2(p / factor), 0).rgb, 1.0);
        return;
    }
    if (mode == 1)
    {
        vec2 scale       = outputSize / inputSize;
        vec2 texel       = uv * inputSize;
        vec2 whole       = floor(texel);
        vec2 centerDist  = fract(texel) - 0.5;
        vec2 regionRange = max(0.5 - 0.5 / scale, 0.0);
        vec2 f           = (centerDist - clamp(centerDist, -regionRange, regionRange)) * scale + 0.5;
        uv               = (whole + f) / inputSize;
    }
    fragColor = vec4(texture(img, uv).rgb, 1.0);
}
