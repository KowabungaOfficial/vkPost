// vkPost's "oled": protects OLED screens, whose pixels wear out where the same bright thing is shown for hours (health bars,
// maps, scores). Parts of the picture that have stood still for oledDelay seconds are slowly dimmed by oledDimming, and are as
// bright as before as soon as they change.
//
// - One of four pixels (of sixteen in 4K) remembers the color it stands at and for how long. Standing there adds to the time,
//   being another color takes away from it, much faster: what something passes in front of is remembered for a moment, and
//   moving grass that comes back to the same green now and then never gets anywhere. What counts is the game's own picture,
//   before the effects: film grain moves everywhere.
// - While the scene moves, only what has sharp edges that stand still counts: a clear sky isn't a HUD.
// - While nearly nothing moves (a pause menu, a board game), everything counts, but takes five times as long.
// - It takes ten seconds until a part is dimmed, so nobody sees it happen. A number that changes lights up with what is around
//   it, and is dimmed again soon if that is.
//
// Part of vkPost, zlib license (see LICENSE).

uniform float oledDimming = 0.4; // how much less light
uniform float oledDelay   = 60.0;
uniform int   oledShow    = 0;

// how long the last frame took, in milliseconds
uniform float oledFrameTime < source = "frametime"; >;

#ifndef BUFFER_COLOR_SPACE
#define BUFFER_COLOR_SPACE 1
#endif

// how many pixels one of the small pictures' pixels stands for, in each direction
#if BUFFER_WIDTH * BUFFER_HEIGHT > 2560 * 1600 + 1000000
#define STEP 4
#else
#define STEP 2
#endif
#define SMALL_W    ((BUFFER_WIDTH + STEP - 1) / STEP)
#define SMALL_H    ((BUFFER_HEIGHT + STEP - 1) / STEP)
#define SMALL_SIZE float2(SMALL_W, SMALL_H)

texture BackBufferTex : COLOR;
sampler BackBuffer { Texture = BackBufferTex; MagFilter = POINT; MinFilter = POINT; };
// the game's picture, before the effects
texture OriginalTex : VKPOST_ORIGINAL;
sampler Original { Texture = OriginalTex; MagFilter = POINT; MinFilter = POINT; };

// the color a pixel stands at
texture ColorTex { Width = SMALL_W; Height = SMALL_H; Format = RGBA16F; };
texture LastColorTex { Width = SMALL_W; Height = SMALL_H; Format = RGBA16F; };
// r: for how many seconds (32 bits: a frame is a very small part of ten minutes). g: how far it's dimmed, from 0 to 1, or from
// -1 to 0 after something that was dimmed has changed
texture StillTex { Width = SMALL_W; Height = SMALL_H; Format = RG32F; };
texture LastStillTex { Width = SMALL_W; Height = SMALL_H; Format = RG32F; };
// for what is around a pixel, in the smaller levels: r: how far it's dimmed, g: it has just changed, b: an edge that stands
// still, a: moves. All of the picture is in the smallest level.
texture AroundTex { Width = SMALL_W; Height = SMALL_H; Format = RGBA8; MipLevels = 12; };

sampler Color { Texture = ColorTex; MagFilter = POINT; MinFilter = POINT; };
sampler LastColor { Texture = LastColorTex; MagFilter = POINT; MinFilter = POINT; };
sampler Still { Texture = StillTex; MagFilter = POINT; MinFilter = POINT; };
sampler LastStill { Texture = LastStillTex; MagFilter = POINT; MinFilter = POINT; };
sampler Around { Texture = AroundTex; AddressU = CLAMP; AddressV = CLAMP; };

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

// a picture with that much of its light
float3 Dimmed(float3 color, float light)
{
#if BUFFER_COLOR_SPACE == 2
    return color * light;
#elif BUFFER_COLOR_SPACE == 3
    return PqEncode(PqDecode(color) * light);
#else
    return color * pow(light, 1.0 / 2.2);
#endif
}

// the pixel that stands for its neighbors
float3 Picture(int2 p)
{
    return ToSignal(tex2Dfetch(Original, min(p * STEP + STEP / 2, int2(BUFFER_WIDTH - 1, BUFFER_HEIGHT - 1))).rgb);
}

float Largest(float3 v)
{
    v = abs(v);
    return max(v.r, max(v.g, v.b));
}

// differences that count, of the signal: noise and compression stay below
#if BUFFER_COLOR_SPACE == 2 || BUFFER_COLOR_SPACE == 3
#define SAME_COLOR 0.04
#else
#define SAME_COLOR 0.07
#endif
// what has stood for less than that is something that moves, what has stood for that long can be an edge
#define MOVES      2.0
#define STANDS     4.0
// how long it takes next to something that is dimmed
#define JOINS      10.0
// how long the memory lasts longer than oledDelay, for what something passes in front of
#define MEMORY     30.0

void PostProcessVS(in uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord.x = (id == 2) ? 2.0 : 0.0;
    texcoord.y = (id == 1) ? 2.0 : 0.0;
    position   = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

void PS_Update(float4 vpos : SV_Position, float2 uv : TEXCOORD, out float4 color : SV_Target0, out float2 still : SV_Target1)
{
    const int2   p    = int2(vpos.xy);
    const float3 now  = Picture(p);
    const float3 last = tex2Dfetch(LastColor, p).rgb;
    const float2 was  = tex2Dfetch(LastStill, p).rg;
    // (after a pause, when the effects were off or the game was loading, a frame isn't that long)
    const float seconds = clamp(oledFrameTime, 0.0, 250.0) / 1000.0;
    const float delay   = max(oledDelay, 0.0);

    if (Largest(now - last) >= SAME_COLOR)
    {
        // forgotten within four seconds
        still.r = was.r - seconds * max(8.0, (delay + MEMORY) / 4.0);
        still.g = was.g > 0.3 ? -1.0 : min(was.g > 0.0 ? 0.0 : was.g + seconds / 3.0, 0.0);
        color   = float4(still.r > 0.0 ? last : now, 1.0);
        still.r = max(still.r, 0.0);
        return;
    }
    // about 50 pixels around it in 1080p
    const float2 level  = 8.0 / SMALL_SIZE;
    const float4 around = (tex2Dlod(Around, float4(uv + float2(-0.75, -0.75) * level, 0.0, 3.0)) + tex2Dlod(Around, float4(uv + float2(0.75, -0.75) * level, 0.0, 3.0))
                           + tex2Dlod(Around, float4(uv + float2(-0.75, 0.75) * level, 0.0, 3.0)) + tex2Dlod(Around, float4(uv + float2(0.75, 0.75) * level, 0.0, 3.0))) / 4.0;
    const float scene   = smoothstep(0.1, 0.4, tex2Dlod(Around, float4(0.5, 0.5, 0.0, 11.0)).a);
    const float counts  = was.r < STANDS + 1.0 ? 1.0 : lerp(0.2, smoothstep(0.01, 0.04, around.b), scene);
    still.r = min(was.r + seconds * counts, delay + MEMORY);
    color   = float4(last, 1.0);
    const bool dims = still.r >= delay || (still.r >= JOINS && around.r > 0.1);
    // not while something next to it has just changed
    const float most = 1.0 - smoothstep(0.005, 0.04, around.g);
    if (was.g < 0.0)
        still.g = min(was.g + seconds / 3.0, 0.0);
    else if (dims && was.g <= most)
        still.g = min(was.g + seconds / 10.0, most);
    else
        still.g = max(was.g - seconds, dims ? most : 0.0);
}

void PS_Store(float4 vpos : SV_Position, float2 uv : TEXCOORD, out float4 color : SV_Target0, out float2 still : SV_Target1)
{
    color = tex2Dfetch(Color, int2(vpos.xy));
    still = tex2Dfetch(Still, int2(vpos.xy)).rg;
}

float4 PS_Around(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const int2   p     = int2(vpos.xy);
    const float2 still = tex2Dfetch(Still, p).rg;
    float        edge  = 0.0;
    if (still.r >= STANDS)
    {
        const int2   right = min(p + int2(1, 0), int2(SMALL_W - 1, SMALL_H - 1)), below = min(p + int2(0, 1), int2(SMALL_W - 1, SMALL_H - 1));
        const float3 here  = tex2Dfetch(Color, p).rgb;
        edge = (Largest(tex2Dfetch(Color, right).rgb - here) > 1.5 * SAME_COLOR && tex2Dfetch(Still, right).r >= STANDS)
                || (Largest(tex2Dfetch(Color, below).rgb - here) > 1.5 * SAME_COLOR && tex2Dfetch(Still, below).r >= STANDS)
                   ? 1.0
                   : 0.0;
    }
    return float4(saturate(still.g), saturate(-still.g), edge, still.r < MOVES ? 1.0 : 0.0);
}

float4 PS_Oled(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const float4 color = tex2Dfetch(BackBuffer, int2(vpos.xy));
    const float  dim   = saturate(1.3 * tex2Dlod(Around, float4(vpos.xy / (STEP * SMALL_SIZE), 0.0, 0.0)).r);
    if (dim <= 0.0)
        return color;
    float3 result = Dimmed(color.rgb, 1.0 - clamp(oledDimming, 0.0, 0.95) * dim);
    if (oledShow)
        result = lerp(result, Dimmed(float3(0.9, 0.1, 0.1), 0.3), 0.6 * dim);
    return float4(result, color.a);
}

technique vkPostOled
{
    pass Update { VertexShader = PostProcessVS; PixelShader = PS_Update; RenderTarget0 = ColorTex; RenderTarget1 = StillTex; }
    pass Store { VertexShader = PostProcessVS; PixelShader = PS_Store; RenderTarget0 = LastColorTex; RenderTarget1 = LastStillTex; }
    pass Around { VertexShader = PostProcessVS; PixelShader = PS_Around; RenderTarget = AroundTex; }
    pass Oled { VertexShader = PostProcessVS; PixelShader = PS_Oled; }
}
