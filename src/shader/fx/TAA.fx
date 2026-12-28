// vkPost's temporal anti-aliasing (taa): the frames before this one, moved to where their content is now, are blended
// with it, which steadies the shimmering and crawling of edges and fine detail (wires, foliage, specular highlights)
// that one-frame anti-aliasing (fxaa, smaa, cmaa2) can't fix, and smooths edges further over time.
//
// A game gives a post-processing layer no motion vectors, so they are estimated from the frames: block matching of the
// brightness, first of blocks of 16 pixels on a quarter size image (around the motion of the last frame, then in three
// steps of 16, 8 and 4 pixels), then of blocks of 8 pixels on a half size image around that, to a fraction of a pixel.
// The history, sampled where the motion points to with a sharp (Catmull-Rom) filter, is limited to the colors around
// the pixel in this frame (variance clipping in YCoCg), so that motion the estimate missed doesn't leave ghosts.
//
// Works on the image as the other built-in effects do: the gamma encoded image for SDR, the HDR10 signal for HDR.
//
// Part of vkPost, zlib license (see LICENSE).

// milliseconds since the effect was made; it doesn't run while the effects are off, so a gap means old frames
uniform float taaTimer < source = "timer"; >;

uniform float taaBlend <
    ui_type = "slider"; ui_min = 0.0; ui_max = 0.95; ui_step = 0.01;
    ui_label = "taaBlend";
    ui_tooltip = "How much of the earlier frames is kept: more is smoother and steadier, less is sharper in motion";
> = 0.85;

uniform bool taaMotionEstimation <
    ui_label = "taaMotionEstimation";
    ui_tooltip = "Follow moving content (camera, objects) with motion estimated from the frames; off: only where nothing moves";
> = true;

uniform float taaSharpen <
    ui_type = "slider"; ui_min = 0.0; ui_max = 1.0; ui_step = 0.05;
    ui_label = "taaSharpen";
    ui_tooltip = "Sharpening of the result, against the softness of blending frames";
> = 0.25;

// reshadeDefines = TAA_DEBUG_MOTION=1 shows the estimated motion as colors (gray none, red right, green down)
#ifndef TAA_DEBUG_MOTION
#define TAA_DEBUG_MOTION 0
#endif

#ifndef BUFFER_COLOR_SPACE
#define BUFFER_COLOR_SPACE 1
#endif

#define FULL_SIZE    float2(BUFFER_WIDTH, BUFFER_HEIGHT)
#define HALF_W       ((BUFFER_WIDTH + 1) / 2)
#define HALF_H       ((BUFFER_HEIGHT + 1) / 2)
#define QUARTER_W    ((BUFFER_WIDTH + 3) / 4)
#define QUARTER_H    ((BUFFER_HEIGHT + 3) / 4)
#define MOTION_W     ((BUFFER_WIDTH + 7) / 8)
#define MOTION_H     ((BUFFER_HEIGHT + 7) / 8)
#define COARSE_W     ((BUFFER_WIDTH + 15) / 16)
#define COARSE_H     ((BUFFER_HEIGHT + 15) / 16)
#define HALF_SIZE    float2(HALF_W, HALF_H)
#define QUARTER_SIZE float2(QUARTER_W, QUARTER_H)
#define MOTION_SIZE  float2(MOTION_W, MOTION_H)
#define COARSE_SIZE  float2(COARSE_W, COARSE_H)

texture BackBufferTex : COLOR;
sampler BackBuffer { Texture = BackBufferTex; MagFilter = POINT; MinFilter = POINT; };
sampler BackBufferLinear { Texture = BackBufferTex; };

texture LumaHalfTex { Width = HALF_W; Height = HALF_H; Format = R16F; };
texture LumaHalfPrevTex { Width = HALF_W; Height = HALF_H; Format = R16F; };
texture LumaQuarterTex { Width = QUARTER_W; Height = QUARTER_H; Format = R16F; };
texture LumaQuarterPrevTex { Width = QUARTER_W; Height = QUARTER_H; Format = R16F; };
texture MotionCoarseTex { Width = COARSE_W; Height = COARSE_H; Format = RG16F; };
texture MotionTex { Width = MOTION_W; Height = MOTION_H; Format = RG16F; };
texture ResolveTex { Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = RGBA16F; };
texture HistoryTex { Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = RGBA16F; };
// 1 once there is a history: textures start at 0 (after a start, a resize or a change of the settings)
// when the history was stored (the timer), 0 before there is one
texture ValidTex { Width = 1; Height = 1; Format = R32F; };

sampler LumaHalf { Texture = LumaHalfTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler LumaHalfPrev { Texture = LumaHalfPrevTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler LumaQuarter { Texture = LumaQuarterTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler LumaQuarterPrev { Texture = LumaQuarterPrevTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler MotionCoarse { Texture = MotionCoarseTex; MagFilter = POINT; MinFilter = POINT; };
sampler Motion { Texture = MotionTex; };
sampler MotionPoint { Texture = MotionTex; MagFilter = POINT; MinFilter = POINT; };
sampler Resolve { Texture = ResolveTex; MagFilter = POINT; MinFilter = POINT; };
sampler History { Texture = HistoryTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler Valid { Texture = ValidTex; MagFilter = POINT; MinFilter = POINT; };

// ---- the signal the effects work on (see shader/hdr.h)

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
    // scRGB (linear BT.709, 1.0 = 80 nits) to the HDR10 signal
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

// ---- brightness at half and quarter size, of this frame and (kept from the last one) the one before

float PS_LumaHalf(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    // a half size texel is between four pixels: the linear filter averages them
    return Luma(ToSignal(tex2Dlod(BackBufferLinear, float4(uv, 0.0, 0.0)).rgb));
}

float PS_LumaQuarter(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return tex2Dlod(LumaHalf, float4(uv, 0.0, 0.0)).r;
}

// ---- motion: where the content of a block of this frame was in the last one, in pixels

// sum of absolute differences of a 4x4 patch around center (in texels of the image) and the last frame's at center + offset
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

// a small cost for motion, so that flat areas (where every offset matches) keep still
float MotionCost(float sad, float2 offsetPixels)
{
    return sad + 0.002 * length(offsetPixels);
}

float2 PS_MotionCoarse(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    if (!taaMotionEstimation)
        return 0.0;
    // the block's center in quarter size texels (a block is 16 pixels, 4 texels)
    const float2 center = (floor(vpos.xy) + 0.5) * 4.0;
    // start at no motion, or the motion of the last frame there (its own estimate, kept in MotionTex)
    float2 best     = 0.0;
    float  bestCost = MotionCost(SadQuarter(center, 0.0), 0.0);
    const float2 previous = round(tex2Dlod(MotionPoint, float4(uv, 0.0, 0.0)).xy / 4.0);
    const float  previousCost = MotionCost(SadQuarter(center, previous), previous * 4.0);
    if (previousCost < bestCost)
    {
        best     = previous;
        bestCost = previousCost;
    }
    // three steps search: 4, 2 and 1 texels (16, 8 and 4 pixels) around the best so far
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
    if (!taaMotionEstimation)
        return 0.0;
    // the block's center in half size texels (a block is 8 pixels, 4 texels)
    const float2 center = (floor(vpos.xy) + 0.5) * 4.0;
    // candidates: no motion, and the coarse motion of this block and of the coarse blocks around it (the coarse blocks
    // are twice as big: the motion of a neighbor can be the right one at the border of an object)
    float2 best     = 0.0;
    float  bestCost = MotionCost(SadHalf(center, 0.0), 0.0);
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
    // every offset of up to 2 texels (4 pixels) around it, and around no motion (small motion is the most common, and a
    // wrong coarse estimate mustn't hide it)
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
    // to a fraction of a texel: one step of Lucas-Kanade optical flow at the best offset (the gradient of the last frame
    // against the remaining difference), which is 0 where the match is exact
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

// ---- the blend of this frame with the moved history

// Catmull-Rom filtered sample (the 16 texels around, in 9 bilinear samples): keeps the history sharp when it is
// moved by a fraction of a pixel
float3 SampleHistory(float2 uv)
{
    const float2 position = uv * FULL_SIZE;
    const float2 texel1   = floor(position - 0.5) + 0.5;
    const float2 f        = position - texel1;
    const float2 w0       = f * (-0.5 + f * (1.0 - 0.5 * f));
    const float2 w1       = 1.0 + f * f * (-2.5 + 1.5 * f);
    const float2 w2       = f * (0.5 + f * (2.0 - 1.5 * f));
    const float2 w3       = f * f * (-0.5 + 0.5 * f);
    const float2 w12      = w1 + w2;
    const float2 at0      = (texel1 - 1.0) / FULL_SIZE;
    const float2 at3      = (texel1 + 2.0) / FULL_SIZE;
    const float2 at12     = (texel1 + w2 / w12) / FULL_SIZE;

    float3 result = 0.0;
    result += tex2Dlod(History, float4(at0.x, at0.y, 0.0, 0.0)).rgb * w0.x * w0.y;
    result += tex2Dlod(History, float4(at12.x, at0.y, 0.0, 0.0)).rgb * w12.x * w0.y;
    result += tex2Dlod(History, float4(at3.x, at0.y, 0.0, 0.0)).rgb * w3.x * w0.y;
    result += tex2Dlod(History, float4(at0.x, at12.y, 0.0, 0.0)).rgb * w0.x * w12.y;
    result += tex2Dlod(History, float4(at12.x, at12.y, 0.0, 0.0)).rgb * w12.x * w12.y;
    result += tex2Dlod(History, float4(at3.x, at12.y, 0.0, 0.0)).rgb * w3.x * w12.y;
    result += tex2Dlod(History, float4(at0.x, at3.y, 0.0, 0.0)).rgb * w0.x * w3.y;
    result += tex2Dlod(History, float4(at12.x, at3.y, 0.0, 0.0)).rgb * w12.x * w3.y;
    result += tex2Dlod(History, float4(at3.x, at3.y, 0.0, 0.0)).rgb * w3.x * w3.y;
    return result;
}

// the point where the line from the box's center to color leaves the box (color itself if it is inside)
float3 ClipToBox(float3 color, float3 boxMin, float3 boxMax)
{
    const float3 center = 0.5 * (boxMax + boxMin);
    // at least a step of 10 bits: the history is kept at 16-bit float precision, and its rounding mustn't count as being
    // outside where a channel doesn't vary (it would pull all channels to the center)
    const float3 extent = max(0.5 * (boxMax - boxMin), 1.0 / 1024.0);
    const float3 offset = color - center;
    const float3 units  = abs(offset / extent);
    const float  most   = max(units.x, max(units.y, units.z));
    return most > 1.0 ? center + offset / most : color;
}

float4 PS_Resolve(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const int2   pixel    = int2(vpos.xy);
    const int2   last     = int2(BUFFER_WIDTH - 1, BUFFER_HEIGHT - 1);
    const float4 original = tex2Dfetch(BackBuffer, pixel);
    const float3 current  = ToYCoCg(ToSignal(original.rgb));

    // the colors around the pixel: their range, mean and deviation
    float3 lowest = current, highest = current, sum = 0.0, squares = 0.0;
    [unroll] for (int y = -1; y <= 1; y++)
    {
        [unroll] for (int x = -1; x <= 1; x++)
        {
            const float3 c = ToYCoCg(ToSignal(tex2Dfetch(BackBuffer, clamp(pixel + int2(x, y), 0, last)).rgb));
            lowest  = min(lowest, c);
            highest = max(highest, c);
            sum += c;
            squares += c * c;
        }
    }
    const float3 mean      = sum / 9.0;
    const float3 deviation = sqrt(abs(squares / 9.0 - mean * mean));
    // the box always holds the pixel itself: a peak or a dip of fine detail must not be pulled to its surroundings
    const float3 boxMin    = min(max(lowest, mean - 1.25 * deviation), current);
    const float3 boxMax    = max(min(highest, mean + 1.25 * deviation), current);

    // the history where the content of this pixel was
    const float2 motion   = taaMotionEstimation ? tex2Dlod(Motion, float4(uv, 0.0, 0.0)).xy : 0.0;
    const float2 previous = uv + motion / FULL_SIZE;
    const bool   inside   = all(previous >= 0.0) && all(previous <= 1.0);
    const float3 history  = ClipToBox(ToYCoCg(SampleHistory(previous)), boxMin, boxMax);

    // how much history: none before there is one or where it comes from outside the image, less in fast motion
    // (and none from before the effects were turned off, or a game paused its frames: that history is another picture)
    const float stored = tex2Dfetch(Valid, int2(0, 0)).r;
    const bool  recent = stored > 0.0 && taaTimer >= stored && taaTimer - stored < 250.0;
    float weight = taaBlend * (recent ? 1.0 : 0.0) * (inside ? 1.0 : 0.0);
    weight *= lerp(1.0, 0.6, saturate(length(motion) / 48.0));
    // weighted by brightness, so that single bright pixels don't flicker (Karis)
    const float a      = (1.0 - weight) / (1.0 + current.x);
    const float b      = weight / (1.0 + history.x);
    const float3 blend = (current * a + history * b) / max(a + b, 1e-6);
    return float4(FromYCoCg(blend), original.a);
}

float4 PS_StoreHistory(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return tex2Dfetch(Resolve, int2(vpos.xy));
}

float PS_StoreLumaHalf(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return tex2Dlod(LumaHalf, float4(uv, 0.0, 0.0)).r;
}

float PS_StoreLumaQuarter(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return tex2Dlod(LumaQuarter, float4(uv, 0.0, 0.0)).r;
}

float PS_Valid(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return max(taaTimer, 0.001);
}

float4 PS_Output(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const int2   pixel  = int2(vpos.xy);
    const int2   last   = int2(BUFFER_WIDTH - 1, BUFFER_HEIGHT - 1);
    const float4 center = tex2Dfetch(Resolve, pixel);
    float3       result = center.rgb;
    if (taaSharpen > 0.0)
    {
        // an unsharp mask of the 4 neighbors, kept within their range (no halos)
        const float3 n = tex2Dfetch(Resolve, clamp(pixel + int2(0, -1), 0, last)).rgb;
        const float3 s = tex2Dfetch(Resolve, clamp(pixel + int2(0, 1), 0, last)).rgb;
        const float3 w = tex2Dfetch(Resolve, clamp(pixel + int2(-1, 0), 0, last)).rgb;
        const float3 e = tex2Dfetch(Resolve, clamp(pixel + int2(1, 0), 0, last)).rgb;
        const float3 lowest  = min(min(min(n, s), min(w, e)), center.rgb);
        const float3 highest = max(max(max(n, s), max(w, e)), center.rgb);
        result               = clamp(center.rgb + taaSharpen * (center.rgb - 0.25 * (n + s + w + e)), lowest, highest);
    }
#if TAA_DEBUG_MOTION
    // the motion as a color: gray is none, red right, green down (64 pixels from gray to full)
    const float2 shown = tex2Dlod(Motion, float4(uv, 0.0, 0.0)).xy;
    return float4(0.5 + shown / 128.0, 0.5, 1.0);
#else
    return float4(FromSignal(result), center.a);
#endif
}

technique TAA <
    ui_tooltip = "vkPost's temporal anti-aliasing with motion estimation";
>
{
    pass LumaHalf { VertexShader = PostProcessVS; PixelShader = PS_LumaHalf; RenderTarget = LumaHalfTex; }
    pass LumaQuarter { VertexShader = PostProcessVS; PixelShader = PS_LumaQuarter; RenderTarget = LumaQuarterTex; }
    pass MotionCoarse { VertexShader = PostProcessVS; PixelShader = PS_MotionCoarse; RenderTarget = MotionCoarseTex; }
    pass MotionFine { VertexShader = PostProcessVS; PixelShader = PS_MotionFine; RenderTarget = MotionTex; }
    pass Resolve { VertexShader = PostProcessVS; PixelShader = PS_Resolve; RenderTarget = ResolveTex; }
    pass StoreHistory { VertexShader = PostProcessVS; PixelShader = PS_StoreHistory; RenderTarget = HistoryTex; }
    pass StoreLumaHalf { VertexShader = PostProcessVS; PixelShader = PS_StoreLumaHalf; RenderTarget = LumaHalfPrevTex; }
    pass StoreLumaQuarter { VertexShader = PostProcessVS; PixelShader = PS_StoreLumaQuarter; RenderTarget = LumaQuarterPrevTex; }
    pass Valid { VertexShader = PostProcessVS; PixelShader = PS_Valid; RenderTarget = ValidTex; }
    pass Output { VertexShader = PostProcessVS; PixelShader = PS_Output; }
}
