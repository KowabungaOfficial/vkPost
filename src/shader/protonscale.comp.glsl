#version 450
// Supersampling in Windows games on X11: Proton scales the game's picture to the window itself, with a small compute shader,
// before vkPost gets it. That shader takes one position of the picture for each pixel of the window, half a pixel beside the
// right one, so that at two or four times the size it reads single pixels of the game and leaves out all others: edges are as
// rough as without supersampling. This one takes its place (src/proton_scale.hpp), with the same inputs. Larger pictures are
// scaled down with the filter of supersample.frag.glsl, all others as Proton does it.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D img; // gives linear light
layout(set = 0, binding = 1) uniform writeonly image2D outImage;

layout(push_constant) uniform Window
{
    vec2 offset;
    vec2 size;
} window;

layout(constant_id = 0) const float sharpness = 0.7;

float weightAt(float x)
{
    float b = 1.0 - sharpness;
    float c = 0.5 * sharpness;
    x       = abs(x);
    if (x < 1.0)
        return ((12.0 - 9.0 * b - 6.0 * c) * x * x * x + (-18.0 + 12.0 * b + 6.0 * c) * x * x + (6.0 - 2.0 * b)) / 6.0;
    if (x < 2.0)
        return ((-b - 6.0 * c) * x * x * x + (6.0 * b + 30.0 * c) * x * x + (-12.0 * b - 48.0 * c) * x + (8.0 * b + 24.0 * c)) / 6.0;
    return 0.0;
}

// one row of the picture, scaled down across
vec4 rowAt(int y, ivec2 end, float ratio, float center)
{
    int   first = int(ceil(center - 2.0 * ratio - 0.5));
    int   last  = int(floor(center + 2.0 * ratio - 0.5));
    vec4  sum   = vec4(0.0);
    float total = 0.0;
    vec4  low   = vec4(1.0e9);
    vec4  high  = vec4(-1.0e9);
    for (int i = first; i <= last; i++)
    {
        vec4  texel = texelFetch(img, ivec2(clamp(i, 0, end.x), y), 0);
        float x     = (float(i) + 0.5 - center) / ratio;
        float w     = weightAt(x);
        sum += w * texel;
        total += w;
        // no brighter or darker than the pixels that it stands for: no halos around edges
        if (abs(x) <= 1.0)
        {
            low  = min(low, texel);
            high = max(high, texel);
        }
    }
    return clamp(sum / total, low, high);
}

void main()
{
    ivec2 at    = ivec2(gl_GlobalInvocationID.xy);
    vec2  game  = vec2(textureSize(img, 0));
    vec2  ratio = game / window.size;
    vec4  color;
    if (any(lessThan(ratio, vec2(1.0))) || all(lessThan(ratio, vec2(1.001))) || any(greaterThan(ratio, vec2(16.0))))
    {
        color = textureLod(img, (vec2(at) - window.offset) / window.size, 0.0);
    }
    else
    {
        vec2  center = (vec2(at) + 0.5) * ratio;
        ivec2 end    = ivec2(game) - 1;
        int   first  = int(ceil(center.y - 2.0 * ratio.y - 0.5));
        int   last   = int(floor(center.y + 2.0 * ratio.y - 0.5));
        vec4  sum    = vec4(0.0);
        float total  = 0.0;
        vec4  low    = vec4(1.0e9);
        vec4  high   = vec4(-1.0e9);
        for (int i = first; i <= last; i++)
        {
            vec4  row = rowAt(clamp(i, 0, end.y), end, ratio.x, center.x);
            float y   = (float(i) + 0.5 - center.y) / ratio.y;
            float w   = weightAt(y);
            sum += w * row;
            total += w;
            if (abs(y) <= 1.0)
            {
                low  = min(low, row);
                high = max(high, row);
            }
        }
        color = clamp(sum / total, low, high);
    }
    color.rgb = mix(color.rgb * 12.92, 1.055 * pow(max(color.rgb, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055, greaterThan(color.rgb, vec3(0.0031308)));
    imageStore(outImage, at, color);
}
