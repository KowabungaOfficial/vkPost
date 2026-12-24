// HDR for the built-in effects.
//
// The effects work on a signal from 0 to 1 whose steps look about the same everywhere, so that their thresholds and
// settings mean the same for every image: the gamma encoded image of an SDR swapchain, and for HDR the HDR10 signal
// (PQ encoded BT.2020 light, 0 to 1 for 0 to 10000 nits), in which highlights are never clipped. An SDR or HDR10
// swapchain holds that signal already (colorEncoding 0). A float swapchain (scRGB) holds linear BT.709 light, 1.0 being
// 80 nits, with values above 1.0 and below 0.0 (colors outside of BT.709): its colors are converted to the HDR10 signal
// and back (colorEncoding 1). A LUT made for HDR10 (PQ input) therefore works for both kinds of HDR games.
//
// Declare the constant before including this file, with the next free ID of the shader:
//     layout(constant_id = N) const int colorEncoding = 0;

const float pqM1 = 0.1593017578125; // 2610 / 16384
const float pqM2 = 78.84375;        // 2523 / 4096 * 128
const float pqC1 = 0.8359375;       // 3424 / 4096
const float pqC2 = 18.8515625;      // 2413 / 4096 * 32
const float pqC3 = 18.6875;         // 2392 / 4096 * 32

// linear light, 1.0 = 10000 nits, to the PQ signal; negative values (outside of the gamut) keep their sign
vec3 pqEncode(vec3 y)
{
    vec3 p = pow(abs(y), vec3(pqM1));
    return sign(y) * pow((pqC1 + pqC2 * p) / (1.0 + pqC3 * p), vec3(pqM2));
}

vec3 pqDecode(vec3 e)
{
    vec3 p = pow(min(abs(e), vec3(1.0)), vec3(1.0 / pqM2));
    return sign(e) * pow(max(p - pqC1, vec3(0.0)) / (pqC2 - pqC3 * p), vec3(1.0 / pqM1));
}

// v * mat3(rows) is the matrix with these rows times v
const mat3 bt709To2020 = mat3(vec3(0.6274040, 0.3292820, 0.0433136),
                              vec3(0.0690970, 0.9195400, 0.0113612),
                              vec3(0.0163916, 0.0880132, 0.8955950));
const mat3 bt2020To709 = mat3(vec3(1.6604910, -0.5876411, -0.0728499),
                              vec3(-0.1245505, 1.1328999, -0.0083494),
                              vec3(-0.0181508, -0.1005789, 1.1187297));

// the image's colors to the signal the effects work on
vec3 toSignal(vec3 color)
{
    if (colorEncoding == 1)
        return pqEncode((color * bt709To2020) * (80.0 / 10000.0));
    return color;
}

// and back; for HDR the signal is limited to the range of HDR10 (0 to 10000 nits)
vec3 fromSignal(vec3 signal)
{
    if (colorEncoding == 1)
        return (pqDecode(signal) * (10000.0 / 80.0)) * bt2020To709;
    return signal;
}

vec4 toSignal(vec4 color)
{
    return vec4(toSignal(color.rgb), color.a);
}

vec4 fromSignal(vec4 signal)
{
    return vec4(fromSignal(signal.rgb), signal.a);
}
