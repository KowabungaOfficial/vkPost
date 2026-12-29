// vkPost's frame generation (frameGeneration = on, 3, 4 or adaptive): a frame between the last one and this one,
// presented before this one, for twice (or three or four times) the frame rate on the screen. Part of the presentation,
// not an effect of the chain. VKPOST_FG_PHASE: where between the last frame (0) and this one (1) the frame is, 0.5 for
// twice the frames; one of these runs for each frame in between (1/3 and 2/3 for three times).
//
// A game gives a post-processing layer no motion vectors, so they are estimated from the frames, with the block matching
// of vkPost's TAA (blocks of 16 pixels on a quarter size image, then of 8 pixels on a half size image, to a fraction of a
// pixel). The frame in between takes each pixel along the motion from both frames: for a pixel p with motion m (where
// this frame's content was in the last one) and the phase t, this frame at p - (1 - t) m and the last one at p + t m,
// weighted t and 1 - t (for t = 1/2 the average of this frame at p - m/2 and the last one at p + m/2).
// Of the motion of its block and of the blocks around it, the one whose two samples match best is taken (the border of a
// moving object, where the block's motion is the background's or the other way round). Where none match (something
// appears or disappears), the sample of this frame is taken. With the hud effect the HUD isn't moved at all. After a pause or on the first frame, it is this frame.
//
// Works on the image as the other built-in effects do: the gamma encoded image for SDR, the HDR10 signal for HDR.
//
// Part of vkPost, zlib license (see LICENSE).

// milliseconds since the effect was made
uniform float fgTimer < source = "timer"; >;

#ifndef VKPOST_FG_PHASE
#define VKPOST_FG_PHASE 0.5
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
// 1 once there is a history: textures start at 0 (after a start, a resize or a change of the settings)
// when the history was stored (the timer), 0 before there is one

sampler LumaHalf { Texture = LumaHalfTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler LumaHalfPrev { Texture = LumaHalfPrevTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler LumaQuarter { Texture = LumaQuarterTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler LumaQuarterPrev { Texture = LumaQuarterPrevTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler MotionCoarse { Texture = MotionCoarseTex; MagFilter = POINT; MinFilter = POINT; };
sampler Motion { Texture = MotionTex; };
sampler MotionPoint { Texture = MotionTex; MagFilter = POINT; MinFilter = POINT; };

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


texture CurrentTex { Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = RGBA16F; };
texture PreviousTex { Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = RGBA16F; };
texture LastTimeTex { Width = 1; Height = 1; Format = R32F; };
sampler Current { Texture = CurrentTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler Previous { Texture = PreviousTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler LastTime { Texture = LastTimeTex; MagFilter = POINT; MinFilter = POINT; };

// ---- the frame in between

float4 PS_Capture(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return tex2Dfetch(BackBuffer, int2(vpos.xy));
}

// how different two colors are (of the signal)
float Difference(float3 a, float3 b)
{
    return dot(abs(a - b), float3(0.299, 0.587, 0.114));
}

float4 PS_Interpolate(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const float4 current = tex2Dfetch(Current, int2(vpos.xy));
    // the first frame, or after a pause (the effects were off): the last frame is too old
    const float stored = tex2Dfetch(LastTime, int2(0, 0)).r;
    if (!(stored > 0.0 && fgTimer >= stored && fgTimer - stored < 250.0))
        return current;
#ifdef VKPOST_HUD_MASK
    // the HUD (alpha 0, from the hud effect) stays where it is, whatever moves behind it: as in this frame
    if (current.a < 0.5)
        return current;
#endif

    float3 best      = current.rgb;
    float  bestError = 1e9;
    const float2 texel = 1.0 / FULL_SIZE;
    [unroll] for (int i = 0; i < 5; i++)
    {
        const float2 at     = uv + float2((i == 1) ? -1.0 : ((i == 2) ? 1.0 : 0.0), (i == 3) ? -1.0 : ((i == 4) ? 1.0 : 0.0)) / MOTION_SIZE;
        const float2 motion = tex2Dlod(Motion, float4(at, 0.0, 0.0)).xy; // pixels: this frame's p was at p + motion
        const float3 now    = tex2Dlod(Current, float4(uv - (1.0 - VKPOST_FG_PHASE) * motion * texel, 0.0, 0.0)).rgb;
        const float3 before = tex2Dlod(Previous, float4(uv + VKPOST_FG_PHASE * motion * texel, 0.0, 0.0)).rgb;
        const float  error  = Difference(now, before) + 0.0005 * length(motion);
        if (error < bestError)
        {
            bestError = error;
            best      = lerp(before, now, VKPOST_FG_PHASE);
        }
    }
    // nothing matches: something appeared or disappeared, this frame's is the one that is there now
    if (bestError > 0.12)
        best = current.rgb;
    return float4(best, current.a);
}

float4 PS_StorePrevious(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return tex2Dfetch(Current, int2(vpos.xy));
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
    return max(fgTimer, 0.001);
}

technique FrameGeneration
{
    pass LumaHalf { VertexShader = PostProcessVS; PixelShader = PS_LumaHalf; RenderTarget = LumaHalfTex; }
    pass LumaQuarter { VertexShader = PostProcessVS; PixelShader = PS_LumaQuarter; RenderTarget = LumaQuarterTex; }
    pass MotionCoarse { VertexShader = PostProcessVS; PixelShader = PS_MotionCoarse; RenderTarget = MotionCoarseTex; }
    pass MotionFine { VertexShader = PostProcessVS; PixelShader = PS_MotionFine; RenderTarget = MotionTex; }
    pass Capture { VertexShader = PostProcessVS; PixelShader = PS_Capture; RenderTarget = CurrentTex; }
    pass Interpolate { VertexShader = PostProcessVS; PixelShader = PS_Interpolate; }
    pass StorePrevious { VertexShader = PostProcessVS; PixelShader = PS_StorePrevious; RenderTarget = PreviousTex; }
    pass StoreLumaHalf { VertexShader = PostProcessVS; PixelShader = PS_StoreLumaHalf; RenderTarget = LumaHalfPrevTex; }
    pass StoreLumaQuarter { VertexShader = PostProcessVS; PixelShader = PS_StoreLumaQuarter; RenderTarget = LumaQuarterPrevTex; }
    pass LastTime { VertexShader = PostProcessVS; PixelShader = PS_LastTime; RenderTarget = LastTimeTex; }
}
