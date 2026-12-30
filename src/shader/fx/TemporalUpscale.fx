// vkPost's temporal upscaling (upscale = temporal): the game's picture at its smaller size into the window's, with what
// earlier frames showed of the same places. Part of the upscaling, not an effect of the chain.
//
// Every frame the picture of the game's size is upsampled to the window's (Catmull-Rom), and blended with the result of
// the last frame, moved along the motion of each place. A game gives a post-processing layer no motion vectors and no
// jitter of its camera, so the motion is estimated from the frames with the block matching of vkPost's TAA and frame
// generation, at the game's size; and only what moves gives the history new detail (each frame samples the moving
// content at other places), what stands still looks like the upsampled picture, without its flicker. Against ghosts the
// history is limited to the colors around the place in this frame (variance clipping in YCoCg), and given up where it
// is far from them, after a pause and on the first frame. Then the result is sharpened (upscaleSharpness, like RCAS).
//
// VKPOST_INPUT_WIDTH and VKPOST_INPUT_HEIGHT: the game's size; BUFFER_WIDTH and BUFFER_HEIGHT are the window's.
// VKPOST_SHARPNESS: 0 to 100.
//
// Part of vkPost, zlib license (see LICENSE).

uniform float tuTimer < source = "timer"; >;

#ifndef BUFFER_COLOR_SPACE
#define BUFFER_COLOR_SPACE 1
#endif
#ifndef VKPOST_INPUT_WIDTH
#define VKPOST_INPUT_WIDTH BUFFER_WIDTH
#endif
#ifndef VKPOST_INPUT_HEIGHT
#define VKPOST_INPUT_HEIGHT BUFFER_HEIGHT
#endif
#ifndef VKPOST_SHARPNESS
#define VKPOST_SHARPNESS 50
#endif

#define IN_W         VKPOST_INPUT_WIDTH
#define IN_H         VKPOST_INPUT_HEIGHT
#define IN_SIZE      float2(IN_W, IN_H)
#define OUT_SIZE     float2(BUFFER_WIDTH, BUFFER_HEIGHT)
#define HALF_W       ((IN_W + 1) / 2)
#define HALF_H       ((IN_H + 1) / 2)
#define QUARTER_W    ((IN_W + 3) / 4)
#define QUARTER_H    ((IN_H + 3) / 4)
#define MOTION_W     ((IN_W + 7) / 8)
#define MOTION_H     ((IN_H + 7) / 8)
#define COARSE_W     ((IN_W + 15) / 16)
#define COARSE_H     ((IN_H + 15) / 16)
#define HALF_SIZE    float2(HALF_W, HALF_H)
#define QUARTER_SIZE float2(QUARTER_W, QUARTER_H)
#define COARSE_SIZE  float2(COARSE_W, COARSE_H)

// the game's picture, of its size
texture BackBufferTex : COLOR;
sampler BackBuffer { Texture = BackBufferTex; MagFilter = POINT; MinFilter = POINT; AddressU = CLAMP; AddressV = CLAMP; };
sampler BackBufferLinear { Texture = BackBufferTex; AddressU = CLAMP; AddressV = CLAMP; };

texture LumaHalfTex { Width = HALF_W; Height = HALF_H; Format = R16F; };
texture LumaHalfPrevTex { Width = HALF_W; Height = HALF_H; Format = R16F; };
texture LumaQuarterTex { Width = QUARTER_W; Height = QUARTER_H; Format = R16F; };
texture LumaQuarterPrevTex { Width = QUARTER_W; Height = QUARTER_H; Format = R16F; };
texture MotionCoarseTex { Width = COARSE_W; Height = COARSE_H; Format = RG16F; };
texture MotionTex { Width = MOTION_W; Height = MOTION_H; Format = RG16F; };
// the window's size: this frame's result and the last one's
texture ResolvedTex { Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = RGBA16F; };
texture HistoryTex { Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = RGBA16F; };
// when the history was stored (the timer), 0 before there is one
texture LastTimeTex { Width = 1; Height = 1; Format = R32F; };

sampler LumaHalf { Texture = LumaHalfTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler LumaHalfPrev { Texture = LumaHalfPrevTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler LumaQuarter { Texture = LumaQuarterTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler LumaQuarterPrev { Texture = LumaQuarterPrevTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler MotionCoarse { Texture = MotionCoarseTex; MagFilter = POINT; MinFilter = POINT; };
sampler Motion { Texture = MotionTex; };
sampler MotionPoint { Texture = MotionTex; MagFilter = POINT; MinFilter = POINT; };
sampler Resolved { Texture = ResolvedTex; MagFilter = POINT; MinFilter = POINT; AddressU = CLAMP; AddressV = CLAMP; };
sampler History { Texture = HistoryTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler LastTime { Texture = LastTimeTex; MagFilter = POINT; MinFilter = POINT; };

// ---- the signal the effects work on (see shader/hdr.h): scRGB as the HDR10 signal, SDR and HDR10 as they are

float3 PqEncode(float3 y)
{
    const float m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    float3 p = pow(abs(y), m1);
    return sign(y) * pow((c1 + c2 * p) / (1.0 + c3 * p), m2);
}

float3 PqDecode(float3 e)
{
    const float m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    float3 p = pow(min(abs(e), 1.0), 1.0 / m2);
    return sign(e) * pow(max(p - c1, 0.0) / (c2 - c3 * p), 1.0 / m1);
}

float3 ToSignal(float3 c)
{
#if BUFFER_COLOR_SPACE == 2
    const float3x3 toBt2020 = float3x3(0.6274040, 0.3292820, 0.0433136, 0.0690970, 0.9195400, 0.0113612, 0.0163916, 0.0880132, 0.8955950);
    return PqEncode(mul(toBt2020, c) * (80.0 / 10000.0));
#else
    return c;
#endif
}

float3 FromSignal(float3 s)
{
#if BUFFER_COLOR_SPACE == 2
    const float3x3 toBt709 = float3x3(1.6604910, -0.5876411, -0.0728499, -0.1245505, 1.1328999, -0.0083494, -0.0181508, -0.1005789, 1.1187297);
    return mul(toBt709, PqDecode(s) * (10000.0 / 80.0));
#else
    return s;
#endif
}

float Luma(float3 signal)
{
    return dot(signal, float3(0.2126, 0.7152, 0.0722));
}

float3 ToYCoCg(float3 c)
{
    return float3(dot(c, float3(0.25, 0.5, 0.25)), dot(c, float3(0.5, 0.0, -0.5)), dot(c, float3(-0.25, 0.5, -0.25)));
}

float3 FromYCoCg(float3 c)
{
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

void PostProcessVS(in uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord.x = (id == 2) ? 2.0 : 0.0;
    texcoord.y = (id == 1) ? 2.0 : 0.0;
    position   = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// ---- the motion, at the game's size (as in FrameGen.fx): where the content of a block of this frame was in the last one

float PS_LumaHalf(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return Luma(ToSignal(tex2Dlod(BackBufferLinear, float4(uv, 0.0, 0.0)).rgb));
}

float PS_LumaQuarter(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return tex2Dlod(LumaHalf, float4(uv, 0.0, 0.0)).r;
}

float SadQuarter(float2 center, float2 offset)
{
    float sad = 0.0;
    [unroll] for (int y = -2; y < 2; y++)
    {
        [unroll] for (int x = -2; x < 2; x++)
        {
            const float2 p = center + float2(x + 0.5, y + 0.5);
            sad += abs(tex2Dlod(LumaQuarter, float4(p / QUARTER_SIZE, 0.0, 0.0)).r
                       - tex2Dlod(LumaQuarterPrev, float4((p + offset) / QUARTER_SIZE, 0.0, 0.0)).r);
        }
    }
    return sad;
}

float SadHalf(float2 center, float2 offset)
{
    float sad = 0.0;
    [unroll] for (int y = -2; y < 2; y++)
    {
        [unroll] for (int x = -2; x < 2; x++)
        {
            const float2 p = center + float2(x + 0.5, y + 0.5);
            sad += abs(tex2Dlod(LumaHalf, float4(p / HALF_SIZE, 0.0, 0.0)).r - tex2Dlod(LumaHalfPrev, float4((p + offset) / HALF_SIZE, 0.0, 0.0)).r);
        }
    }
    return sad;
}

float MotionCost(float sad, float2 offsetPixels)
{
    return sad + 0.002 * length(offsetPixels);
}

float2 PS_MotionCoarse(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const float2 center   = (floor(vpos.xy) + 0.5) * 4.0;
    float2       best     = 0.0;
    float        bestCost = MotionCost(SadQuarter(center, 0.0), 0.0);
    const float2 previous     = round(tex2Dlod(MotionPoint, float4(uv, 0.0, 0.0)).xy / 4.0);
    const float  previousCost = MotionCost(SadQuarter(center, previous), previous * 4.0);
    if (previousCost < bestCost)
    {
        best     = previous;
        bestCost = previousCost;
    }
    [unroll] for (int s = 0; s < 3; s++)
    {
        const float  stepSize = (s == 0) ? 4.0 : ((s == 1) ? 2.0 : 1.0);
        const float2 around   = best;
        [unroll] for (int i = 0; i < 8; i++)
        {
            const float2 direction = float2((i == 0 || i == 3 || i == 5) ? -1.0 : ((i == 2 || i == 4 || i == 7) ? 1.0 : 0.0),
                                            (i < 3) ? -1.0 : ((i > 4) ? 1.0 : 0.0));
            const float2 candidate = around + direction * stepSize;
            const float  cost      = MotionCost(SadQuarter(center, candidate), candidate * 4.0);
            if (cost < bestCost)
            {
                best     = candidate;
                bestCost = cost;
            }
        }
    }
    return best * 4.0;
}

float2 PS_MotionFine(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const float2 center   = (floor(vpos.xy) + 0.5) * 4.0;
    float2       best     = 0.0;
    float        bestCost = MotionCost(SadHalf(center, 0.0), 0.0);
    [unroll] for (int i = 0; i < 5; i++)
    {
        const float2 at        = uv + float2((i == 1) ? -1.0 : ((i == 2) ? 1.0 : 0.0), (i == 3) ? -1.0 : ((i == 4) ? 1.0 : 0.0)) / COARSE_SIZE;
        const float2 candidate = round(tex2Dlod(MotionCoarse, float4(at, 0.0, 0.0)).xy / 2.0);
        const float  cost      = MotionCost(SadHalf(center, candidate), candidate * 2.0);
        if (cost < bestCost)
        {
            best     = candidate;
            bestCost = cost;
        }
    }
    const float2 around = best;
    [unroll] for (int g = 0; g < 2; g++)
    {
        const float2 origin = (g == 0) ? around : 0.0;
        if (g == 1 && all(around == 0.0))
            break;
        [unroll] for (int y = -2; y <= 2; y++)
        {
            [unroll] for (int x = -2; x <= 2; x++)
            {
                const float2 candidate = origin + float2(x, y);
                const float  cost      = MotionCost(SadHalf(center, candidate), candidate * 2.0);
                if (cost < bestCost)
                {
                    best     = candidate;
                    bestCost = cost;
                }
            }
        }
    }
    // to a fraction of a texel: one step of Lucas-Kanade at the best offset
    float a11 = 0.0, a12 = 0.0, a22 = 0.0, b1 = 0.0, b2 = 0.0;
    [unroll] for (int y = -2; y < 2; y++)
    {
        [unroll] for (int x = -2; x < 2; x++)
        {
            const float2 p  = center + float2(x + 0.5, y + 0.5);
            const float2 q  = (p + best) / HALF_SIZE;
            const float2 dx = float2(1.0, 0.0) / HALF_SIZE, dy = float2(0.0, 1.0) / HALF_SIZE;
            const float  ix = 0.5 * (tex2Dlod(LumaHalfPrev, float4(q + dx, 0.0, 0.0)).r - tex2Dlod(LumaHalfPrev, float4(q - dx, 0.0, 0.0)).r);
            const float  iy = 0.5 * (tex2Dlod(LumaHalfPrev, float4(q + dy, 0.0, 0.0)).r - tex2Dlod(LumaHalfPrev, float4(q - dy, 0.0, 0.0)).r);
            const float  e  = tex2Dlod(LumaHalfPrev, float4(q, 0.0, 0.0)).r - tex2Dlod(LumaHalf, float4(p / HALF_SIZE, 0.0, 0.0)).r;
            a11 += ix * ix;
            a12 += ix * iy;
            a22 += iy * iy;
            b1 += ix * e;
            b2 += iy * e;
        }
    }
    const float determinant = a11 * a22 - a12 * a12;
    float2      fraction    = 0.0;
    if (determinant > 1e-8)
        fraction = clamp(-float2(a22 * b1 - a12 * b2, a11 * b2 - a12 * b1) / determinant, -0.5, 0.5);
    return (best + fraction) * 2.0;
}

// ---- the result at the window's size

// Catmull-Rom with 9 bilinear taps (the four center taps of each row and column as one): the game's picture as the signal
float3 CatmullRomInput(float2 uv)
{
    const float2 position = uv * IN_SIZE;
    const float2 center   = floor(position - 0.5) + 0.5;
    const float2 f = position - center, f2 = f * f, f3 = f2 * f;
    const float2 w0 = -0.5 * f3 + f2 - 0.5 * f;
    const float2 w1 = 1.5 * f3 - 2.5 * f2 + 1.0;
    const float2 w2 = -1.5 * f3 + 2.0 * f2 + 0.5 * f;
    const float2 w3 = 0.5 * f3 - 0.5 * f2;
    const float2 w12 = w1 + w2;
    const float2 t0 = (center - 1.0) / IN_SIZE, t3 = (center + 2.0) / IN_SIZE, t12 = (center + w2 / w12) / IN_SIZE;
    float3 c = 0.0;
    c += ToSignal(tex2Dlod(BackBufferLinear, float4(t0.x, t0.y, 0.0, 0.0)).rgb) * w0.x * w0.y;
    c += ToSignal(tex2Dlod(BackBufferLinear, float4(t12.x, t0.y, 0.0, 0.0)).rgb) * w12.x * w0.y;
    c += ToSignal(tex2Dlod(BackBufferLinear, float4(t3.x, t0.y, 0.0, 0.0)).rgb) * w3.x * w0.y;
    c += ToSignal(tex2Dlod(BackBufferLinear, float4(t0.x, t12.y, 0.0, 0.0)).rgb) * w0.x * w12.y;
    c += ToSignal(tex2Dlod(BackBufferLinear, float4(t12.x, t12.y, 0.0, 0.0)).rgb) * w12.x * w12.y;
    c += ToSignal(tex2Dlod(BackBufferLinear, float4(t3.x, t12.y, 0.0, 0.0)).rgb) * w3.x * w12.y;
    c += ToSignal(tex2Dlod(BackBufferLinear, float4(t0.x, t3.y, 0.0, 0.0)).rgb) * w0.x * w3.y;
    c += ToSignal(tex2Dlod(BackBufferLinear, float4(t12.x, t3.y, 0.0, 0.0)).rgb) * w12.x * w3.y;
    c += ToSignal(tex2Dlod(BackBufferLinear, float4(t3.x, t3.y, 0.0, 0.0)).rgb) * w3.x * w3.y;
    return c;
}

// the same of the history, at the window's size (YCoCg of the signal)
float3 CatmullRomHistory(float2 uv)
{
    const float2 position = uv * OUT_SIZE;
    const float2 center   = floor(position - 0.5) + 0.5;
    const float2 f = position - center, f2 = f * f, f3 = f2 * f;
    const float2 w0 = -0.5 * f3 + f2 - 0.5 * f;
    const float2 w1 = 1.5 * f3 - 2.5 * f2 + 1.0;
    const float2 w2 = -1.5 * f3 + 2.0 * f2 + 0.5 * f;
    const float2 w3 = 0.5 * f3 - 0.5 * f2;
    const float2 w12 = w1 + w2;
    const float2 t0 = (center - 1.0) / OUT_SIZE, t3 = (center + 2.0) / OUT_SIZE, t12 = (center + w2 / w12) / OUT_SIZE;
    float3 c = 0.0;
    c += tex2Dlod(History, float4(t0.x, t0.y, 0.0, 0.0)).rgb * w0.x * w0.y;
    c += tex2Dlod(History, float4(t12.x, t0.y, 0.0, 0.0)).rgb * w12.x * w0.y;
    c += tex2Dlod(History, float4(t3.x, t0.y, 0.0, 0.0)).rgb * w3.x * w0.y;
    c += tex2Dlod(History, float4(t0.x, t12.y, 0.0, 0.0)).rgb * w0.x * w12.y;
    c += tex2Dlod(History, float4(t12.x, t12.y, 0.0, 0.0)).rgb * w12.x * w12.y;
    c += tex2Dlod(History, float4(t3.x, t12.y, 0.0, 0.0)).rgb * w3.x * w12.y;
    c += tex2Dlod(History, float4(t0.x, t3.y, 0.0, 0.0)).rgb * w0.x * w3.y;
    c += tex2Dlod(History, float4(t12.x, t3.y, 0.0, 0.0)).rgb * w12.x * w3.y;
    c += tex2Dlod(History, float4(t3.x, t3.y, 0.0, 0.0)).rgb * w3.x * w3.y;
    return c;
}

// the point where the line from the box's center to color leaves the box (color itself if it is inside), as in TAA.fx
float3 ClipToBox(float3 color, float3 boxMin, float3 boxMax)
{
    const float3 center = 0.5 * (boxMax + boxMin);
    // at least a step of 10 bits: the history's 16-bit float rounding mustn't count as being outside
    const float3 extent = max(0.5 * (boxMax - boxMin), 1.0 / 1024.0);
    const float3 offset = color - center;
    const float3 units  = abs(offset / extent);
    const float  most   = max(units.x, max(units.y, units.z));
    return most > 1.0 ? center + offset / most : color;
}

float4 PS_Resolve(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const float3 current  = CatmullRomInput(uv);
    const float  alpha    = tex2Dlod(BackBufferLinear, float4(uv, 0.0, 0.0)).a;
    const float3 currentY = ToYCoCg(current);
    // the colors around the place in this frame, its 3x3 pixels at the game's size: their range, mean and deviation
    const int2 pixel = int2(floor(uv * IN_SIZE));
    float3     lowest = currentY, highest = currentY, mean = 0.0, squares = 0.0;
    [unroll] for (int y = -1; y <= 1; y++)
    {
        [unroll] for (int x = -1; x <= 1; x++)
        {
            const int2   at = clamp(pixel + int2(x, y), int2(0, 0), int2(IN_W - 1, IN_H - 1));
            const float3 c  = ToYCoCg(ToSignal(tex2Dfetch(BackBuffer, at).rgb));
            lowest  = min(lowest, c);
            highest = max(highest, c);
            mean += c;
            squares += c * c;
        }
    }
    mean /= 9.0;
    const float3 sigma = sqrt(abs(squares / 9.0 - mean * mean));
    // the box always holds this frame's color here: a peak or a dip of fine detail must not be pulled to its surroundings
    const float3 boxMin = min(max(lowest, mean - 1.25 * sigma), currentY);
    const float3 boxMax = max(min(highest, mean + 1.25 * sigma), currentY);

    // the first frame, or after a pause (the effects were off): there is no history
    const float stored = tex2Dfetch(LastTime, int2(0, 0)).r;
    const bool  fresh  = !(stored > 0.0 && tuTimer >= stored && tuTimer - stored < 250.0);
    // where this place was in the last frame: motion is in pixels of the game's size
    float2 motion = tex2Dlod(Motion, float4(uv, 0.0, 0.0)).xy;
#ifdef VKPOST_HUD_MASK
    // the HUD (alpha 0, from the hud effect) stays where it is, whatever moves behind it
    motion *= step(0.5, alpha);
#endif
    const float2 previous = uv + motion / IN_SIZE;
    if (fresh || any(previous < 0.0) || any(previous > 1.0))
        return float4(current, alpha);

    // the history (kept in YCoCg) limited to what is around in this frame; less of it in fast motion
    const float3 history = ClipToBox(CatmullRomHistory(previous), boxMin, boxMax);
    const float  weight  = 0.9 * lerp(1.0, 0.7, saturate(length(motion) / 32.0));
    // weighted by brightness, so that single bright pixels don't flicker (Karis)
    const float  a     = (1.0 - weight) / (1.0 + max(currentY.x, 0.0));
    const float  b     = weight / (1.0 + max(history.x, 0.0));
    const float3 blend = (currentY * a + history * b) / max(a + b, 1e-6);
    return float4(FromYCoCg(blend), alpha);
}

// the result sharpened (RCAS's way: as much as the neighbors allow without overshooting)
float4 PS_Output(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const int2   p = int2(vpos.xy);
    const float4 center = tex2Dfetch(Resolved, p);
    const float3 e      = center.rgb;
#if VKPOST_SHARPNESS > 0
    const float3 b = tex2Dfetch(Resolved, p + int2(0, -1)).rgb, d = tex2Dfetch(Resolved, p + int2(-1, 0)).rgb;
    const float3 f = tex2Dfetch(Resolved, p + int2(1, 0)).rgb, h = tex2Dfetch(Resolved, p + int2(0, 1)).rgb;
    const float3 mn = min(min(b, d), min(f, h)), mx = max(max(b, d), max(f, h));
    const float3 hitMin = mn / (4.0 * mx + 1e-5), hitMax = (1.0 - mx) / (4.0 * mn - 4.0 - 1e-5);
    const float  amount = exp2(-2.0 * (1.0 - VKPOST_SHARPNESS / 100.0));
    const float3 lobeRgb = max(-hitMin, hitMax);
    const float  lobe    = max(-0.1875, min(max(lobeRgb.r, max(lobeRgb.g, lobeRgb.b)), 0.0)) * amount;
    const float3 sharpened = (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);
    return float4(FromSignal(sharpened), center.a);
#else
    return float4(FromSignal(e), center.a);
#endif
}

float4 PS_StoreHistory(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return float4(ToYCoCg(tex2Dfetch(Resolved, int2(vpos.xy)).rgb), 1.0);
}

float PS_StoreLumaHalf(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return tex2Dfetch(LumaHalf, int2(vpos.xy)).r;
}

float PS_StoreLumaQuarter(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return tex2Dfetch(LumaQuarter, int2(vpos.xy)).r;
}

float PS_LastTime(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return max(tuTimer, 0.001);
}

technique TemporalUpscale
{
    pass LumaHalf { VertexShader = PostProcessVS; PixelShader = PS_LumaHalf; RenderTarget = LumaHalfTex; }
    pass LumaQuarter { VertexShader = PostProcessVS; PixelShader = PS_LumaQuarter; RenderTarget = LumaQuarterTex; }
    pass MotionCoarse { VertexShader = PostProcessVS; PixelShader = PS_MotionCoarse; RenderTarget = MotionCoarseTex; }
    pass MotionFine { VertexShader = PostProcessVS; PixelShader = PS_MotionFine; RenderTarget = MotionTex; }
    pass Resolve { VertexShader = PostProcessVS; PixelShader = PS_Resolve; RenderTarget = ResolvedTex; }
    pass Output { VertexShader = PostProcessVS; PixelShader = PS_Output; }
    pass StoreHistory { VertexShader = PostProcessVS; PixelShader = PS_StoreHistory; RenderTarget = HistoryTex; }
    pass StoreLumaHalf { VertexShader = PostProcessVS; PixelShader = PS_StoreLumaHalf; RenderTarget = LumaHalfPrevTex; }
    pass StoreLumaQuarter { VertexShader = PostProcessVS; PixelShader = PS_StoreLumaQuarter; RenderTarget = LumaQuarterPrevTex; }
    pass LastTime { VertexShader = PostProcessVS; PixelShader = PS_LastTime; RenderTarget = LastTimeTex; }
}
