// The filter that scales a supersampled picture down (supersample.frag.glsl, protonscale.comp.glsl): the weight of a pixel that
// is x pixels of the window away. The cubic filters of Mitchell and Netravali: from a soft B-spline (supersamplingSharpness
// 0.0) over one that keeps details as they are (0.7) to one that makes them stand out (1.0). That one is sharper than the
// plain average of the pixels, which is what DSR shows without its smoothness. Filters like it draw rings around edges:
// who uses this keeps the result between the darkest and the brightest pixel.
float weightOf(float x, float setting)
{
    float soft  = clamp(setting / 0.7, 0.0, 1.0);
    float sharp = clamp((setting - 0.7) / 0.3, 0.0, 1.0);
    float b     = 1.0 - soft - 0.6 * sharp;
    float c     = 0.75 * soft + 0.25 * sharp;
    x           = abs(x);
    if (x < 1.0)
        return ((12.0 - 9.0 * b - 6.0 * c) * x * x * x + (-18.0 + 12.0 * b + 6.0 * c) * x * x + (6.0 - 2.0 * b)) / 6.0;
    if (x < 2.0)
        return ((-b - 6.0 * c) * x * x * x + (6.0 * b + 30.0 * c) * x * x + (-12.0 * b - 48.0 * c) * x + (8.0 * b + 24.0 * c)) / 6.0;
    return 0.0;
}
