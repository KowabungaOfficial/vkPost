// vkPost's "hud": keeps the effects before it in the chain off the game's HUD. Where the HUD is, the game's own picture
// goes on to the effects after this one (color corrections for the screen or for eyes, say) and to the window.
//
// A layer below the game isn't told what the HUD is. It is found in the picture: its edges (letters, frames of bars, map
// lines) stay where they are while the edges of the scene move with the camera.
// - Each pixel (one of four, enough for the lines of letters) remembers its color for as long as it stays the same. While
//   it does, it counts how much of the scene's edges moved on. An edge that stayed when the scene's were replaced many
//   times over belongs to the HUD. Only what happens counts, not time: nothing is learned from a scene that
//   stands still, or where only a part of it moves (characters in front of a still background).
// - Blocks of 16x16 pixels (8x8 up to 576p, 32x32 at 4K) with enough of such edges are HUD, the gaps between them (the inside of a bar
//   or a map) too, with a soft border around them. A part of the HUD that changes (the number of shots left) stays HUD, one
//   that disappears isn't one anymore once the scene moves there.
// - Not in the middle of the picture: what stands still there is the character, the car or the weapon.
// hudAreas and hudExceptAreas say it by hand, where it finds too little or too much.
//
// With an opaque window the alpha of the result says where the HUD is (0), for what comes after: frame generation and
// temporal upscaling leave it where it is, whatever moves behind it.
//
// Part of vkPost, zlib license (see LICENSE).

uniform int   hudDetect      = 1;
uniform float hudSensitivity = 0.5;
uniform int   hudShow        = 0;

#ifndef BUFFER_COLOR_SPACE
#define BUFFER_COLOR_SPACE 1
#endif
// whether the alpha goes to nobody but vkPost (the window is opaque)
#ifndef VKPOST_HUD_ALPHA
#define VKPOST_HUD_ALPHA 0
#endif
// rectangles: left, top, right, bottom, from 0 to 1
#ifndef VKPOST_HUD_AREAS
#define VKPOST_HUD_AREAS float4(0.0, 0.0, 0.0, 0.0)
#define VKPOST_HUD_AREA_COUNT 1
#endif
#ifndef VKPOST_HUD_EXCEPTS
#define VKPOST_HUD_EXCEPTS float4(0.0, 0.0, 0.0, 0.0)
#define VKPOST_HUD_EXCEPT_COUNT 1
#endif

#define HALF_W    ((BUFFER_WIDTH + 1) / 2)
#define HALF_H    ((BUFFER_HEIGHT + 1) / 2)
#define HALF_SIZE float2(HALF_W, HALF_H)
// blocks of 8x8 half size pixels, smaller and bigger ones where the HUD is drawn smaller or bigger
#if BUFFER_HEIGHT <= 576
#define BLOCK       4
#define BLOCK_LEVEL 0
#elif BUFFER_HEIGHT <= 1600
#define BLOCK       8
#define BLOCK_LEVEL 0
#elif BUFFER_HEIGHT <= 3200
#define BLOCK       16
#define BLOCK_LEVEL 1
#else
#define BLOCK       32
#define BLOCK_LEVEL 2
#endif
#define BLOCK_W    ((HALF_W + BLOCK - 1) / BLOCK)
#define BLOCK_H    ((HALF_H + BLOCK - 1) / BLOCK)
#define BLOCK_SIZE float2(BLOCK_W, BLOCK_H)
// the mip level with a texel per block, and the levels of a texture of blocks down to one texel
#if BLOCK == 4
#define EDGE_LEVEL 2
#elif BLOCK == 8
#define EDGE_LEVEL 3
#elif BLOCK == 16
#define EDGE_LEVEL 4
#else
#define EDGE_LEVEL 5
#endif
#if BLOCK_W >= 256 || BLOCK_H >= 256
#define BLOCK_LEVELS 9
#elif BLOCK_W >= 128 || BLOCK_H >= 128
#define BLOCK_LEVELS 8
#elif BLOCK_W >= 64 || BLOCK_H >= 64
#define BLOCK_LEVELS 7
#elif BLOCK_W >= 32 || BLOCK_H >= 32
#define BLOCK_LEVELS 6
#elif BLOCK_W >= 16 || BLOCK_H >= 16
#define BLOCK_LEVELS 5
#elif BLOCK_W >= 8 || BLOCK_H >= 8
#define BLOCK_LEVELS 4
#else
#define BLOCK_LEVELS 1
#endif

texture BackBufferTex : COLOR;
sampler BackBuffer { Texture = BackBufferTex; MagFilter = POINT; MinFilter = POINT; };
// the game's picture, before the effects
texture OriginalTex : VKPOST_ORIGINAL;
sampler Original { Texture = OriginalTex; MagFilter = POINT; MinFilter = POINT; };

// rgb: the color the pixel has stayed at, a: how much of the scene moved on meanwhile (1: enough)
texture StateTex { Width = HALF_W; Height = HALF_H; Format = RGBA16F; };
texture LastStateTex { Width = HALF_W; Height = HALF_H; Format = RGBA16F; };
// r: an edge that is here now, g: an edge whose place changed (one that came or one that went)
texture EdgesTex { Width = HALF_W; Height = HALF_H; Format = RG8; MipLevels = EDGE_LEVEL + 1; };
// per block: r: whether it has edges, g: whether some of them were replaced, b: how much of them
texture MovedTex { Width = BLOCK_W; Height = BLOCK_H; Format = RGBA8; MipLevels = BLOCK_LEVELS; };
// an edge of the HUD
texture HudEdgesTex { Width = HALF_W; Height = HALF_H; Format = R8; MipLevels = BLOCK_LEVEL + 1; };
texture BlocksTex { Width = BLOCK_W; Height = BLOCK_H; Format = R8; };
texture GrownTex { Width = BLOCK_W; Height = BLOCK_H; Format = R8; };
texture ClosedTex { Width = BLOCK_W; Height = BLOCK_H; Format = R8; };
texture MaskTex { Width = BLOCK_W; Height = BLOCK_H; Format = R16F; };
texture LastMaskTex { Width = BLOCK_W; Height = BLOCK_H; Format = R16F; };

sampler State { Texture = StateTex; MagFilter = POINT; MinFilter = POINT; };
sampler LastState { Texture = LastStateTex; MagFilter = POINT; MinFilter = POINT; };
sampler Edges { Texture = EdgesTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler Moved { Texture = MovedTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler HudEdges { Texture = HudEdgesTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler Blocks { Texture = BlocksTex; MagFilter = POINT; MinFilter = POINT; AddressU = CLAMP; AddressV = CLAMP; };
sampler Grown { Texture = GrownTex; MagFilter = POINT; MinFilter = POINT; AddressU = CLAMP; AddressV = CLAMP; };
sampler Closed { Texture = ClosedTex; MagFilter = POINT; MinFilter = POINT; };
sampler Mask { Texture = MaskTex; AddressU = CLAMP; AddressV = CLAMP; };
sampler LastMask { Texture = LastMaskTex; MagFilter = POINT; MinFilter = POINT; };

// ---- the signal the effects work on (see shader/hdr.h)

float3 PqEncode(float3 y)
{
    const float m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    float3 p = pow(abs(y), m1);
    return sign(y) * pow((c1 + c2 * p) / (1.0 + c3 * p), m2);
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

float Luma(float3 signal)
{
    return dot(signal, float3(0.2126, 0.7152, 0.0722));
}

// the pixel of the game's picture that stands for its 2x2. Not their average: a letter's line is one or two pixels wide, and
// an average of it and the scene behind it would change with the scene
float3 Picture(int2 p)
{
    return ToSignal(tex2Dfetch(Original, min(p * 2, int2(BUFFER_WIDTH - 1, BUFFER_HEIGHT - 1))).rgb);
}

float Contrast(float3 a, float3 b)
{
    const float3 d = abs(a - b);
    return max(d.r, max(d.g, d.b));
}

// differences that count, of the signal: noise and compression stay below, the outline of a letter is above
// (of the HDR10 signal, whose lower 58% are what SDR shows on a screen of 200 nits, in HDR)
#if BUFFER_COLOR_SPACE == 2 || BUFFER_COLOR_SPACE == 3
#define SAME_COLOR 0.04
#define EDGE       0.07
#else
#define SAME_COLOR 0.07
#define EDGE       0.12
#endif
// how often the scene's edges must have been replaced for an edge that stayed to be the HUD's
#define ENOUGH     lerp(120.0, 40.0, hudSensitivity)

void PostProcessVS(in uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord.x = (id == 2) ? 2.0 : 0.0;
    texcoord.y = (id == 1) ? 2.0 : 0.0;
    position   = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// ---- which pixels stay and which move

float4 PS_Edges(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const int2   p     = int2(vpos.xy);
    const int2   right = min(p + int2(1, 0), int2(HALF_W - 1, HALF_H - 1)), below = min(p + int2(0, 1), int2(HALF_W - 1, HALF_H - 1));
    const float3 now   = Picture(p);
    const float  edge  = step(EDGE, max(Contrast(now, Picture(right)), Contrast(now, Picture(below))));
    // an edge that went is seen in the colors the pixels had
    const float3 last     = tex2Dfetch(LastState, p).rgb;
    const float  lastEdge = step(EDGE, max(Contrast(last, tex2Dfetch(LastState, right).rgb), Contrast(last, tex2Dfetch(LastState, below).rgb)));
    return float4(edge, step(SAME_COLOR, Contrast(now, last)) * max(edge, lastEdge), 0.0, 1.0);
}

float4 PS_Moved(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const float2 edges = tex2Dlod(Edges, float4((floor(vpos.xy) + 0.5) * BLOCK / HALF_SIZE, 0.0, EDGE_LEVEL)).rg;
    if (edges.r < 0.03 && edges.g < 0.03)
        return 0.0;
    return float4(1.0, edges.g > 0.02 ? 1.0 : 0.0, saturate(edges.g / max(edges.r, 0.03)), 1.0);
}

// how much of the scene's edges were replaced since the last frame, 0 if it isn't the scene that moves
float Moving()
{
    const float3 all = tex2Dlod(Moved, float4(0.5, 0.5, 0.0, BLOCK_LEVELS - 1)).rgb;
    // when the camera moves, edges change nearly everywhere but in the HUD. In a still scene with characters in front of it
    // they change here and there, and the background isn't the HUD
    return all.g > lerp(0.7, 0.5, hudSensitivity) * all.r ? all.b / max(all.r, 0.01) : 0.0;
}

float4 PS_State(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const int2   p      = int2(vpos.xy);
    const float3 now    = Picture(p);
    const float4 last   = tex2Dfetch(LastState, p);
    const float  moving = Moving();
    // the color it had when it last changed is what it is compared with: a scene that drifts slowly gets away from it
    if (Contrast(now, last.rgb) < SAME_COLOR)
        return float4(last.rgb, min(last.a + moving / ENOUGH, 1.0));
    // where the HUD is, a change can be the HUD's own; one after the other while the scene moves are the scene's
    const bool hud = tex2Dlod(LastMask, float4(uv, 0.0, 0.0)).r > 0.5;
    return float4(now, hud ? last.a * lerp(1.0, 0.5, moving) : 0.0);
}

float PS_HudEdges(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const int2  p      = int2(vpos.xy);
    const float needed = tex2Dlod(LastMask, float4(uv, 0.0, 0.0)).r > 0.5 ? 0.2 : 0.99;
    return (tex2Dfetch(Edges, p).r > 0.5 && tex2Dfetch(State, p).a >= needed) ? 1.0 : 0.0;
}

float4 PS_StoreState(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return tex2Dfetch(State, int2(vpos.xy));
}

// ---- blocks

float PS_Blocks(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    // how much of the block are edges of the HUD: 16 samples, of 2x2 texels each in a block of 8x8
    float        sum    = 0.0;
    const float2 origin = floor(vpos.xy) * BLOCK;
    [unroll] for (int y = 0; y < 4; y++)
    {
        [unroll] for (int x = 0; x < 4; x++)
            sum += tex2Dlod(HudEdges, float4((origin + (float2(x, y) * 2.0 + 1.0) * (BLOCK / 8.0)) / HALF_SIZE, 0.0, BLOCK_LEVEL)).r;
    }
    // it takes less to stay than to become HUD
    const float needed = lerp(0.12, 0.05, hudSensitivity) * (tex2Dfetch(LastMask, int2(vpos.xy)).r > 0.5 ? 0.4 : 1.0);
    // the middle of the picture: an ellipse of 60% of its size
    const float2 center = (vpos.xy / BLOCK_SIZE - 0.5) / 0.3;
    return (sum / 16.0 >= needed && dot(center, center) > 1.0) ? 1.0 : 0.0;
}

// the gaps of up to four blocks are filled: grown by three, shrunk by two (one stays, around everything)
float PS_Grow(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    float result = 0.0;
    [unroll] for (int y = -3; y <= 3; y++)
    {
        [unroll] for (int x = -3; x <= 3; x++)
            result = max(result, tex2Dlod(Blocks, float4(uv + float2(x, y) / BLOCK_SIZE, 0.0, 0.0)).r);
    }
    return result;
}

float PS_Shrink(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    float result = 1.0;
    [unroll] for (int y = -2; y <= 2; y++)
    {
        [unroll] for (int x = -2; x <= 2; x++)
            result = min(result, tex2Dlod(Grown, float4(uv + float2(x, y) / BLOCK_SIZE, 0.0, 0.0)).r);
    }
    return result;
}

float PS_Mask(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    // it appears and disappears within a few frames, not at once
    const int2 p = int2(vpos.xy);
    return lerp(tex2Dfetch(LastMask, p).r, tex2Dfetch(Closed, p).r, 0.2);
}

float PS_StoreMask(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    return tex2Dfetch(Mask, int2(vpos.xy)).r;
}

// ---- the result

// 1 inside of a rectangle, with a soft border of 8 pixels outside of it
float Inside(float2 uv, float4 area)
{
    if (area.z <= area.x || area.w <= area.y)
        return 0.0;
    const float2 outside = max(max(area.xy - uv, uv - area.zw), 0.0) * float2(BUFFER_WIDTH, BUFFER_HEIGHT);
    return saturate(1.0 - length(outside) / 8.0);
}

float4 PS_Hud(float4 vpos : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    static const float4 areas[VKPOST_HUD_AREA_COUNT]    = { VKPOST_HUD_AREAS };
    static const float4 excepts[VKPOST_HUD_EXCEPT_COUNT] = { VKPOST_HUD_EXCEPTS };

    // half a block of a soft border: the linear filter's
    float mask = hudDetect ? smoothstep(0.15, 0.6, tex2Dlod(Mask, float4(uv, 0.0, 0.0)).r) : 0.0;
    [unroll] for (int e = 0; e < VKPOST_HUD_EXCEPT_COUNT; e++)
        mask *= 1.0 - Inside(uv, excepts[e]);
    [unroll] for (int a = 0; a < VKPOST_HUD_AREA_COUNT; a++)
        mask = max(mask, Inside(uv, areas[a]));

    const float4 processed = tex2Dfetch(BackBuffer, int2(vpos.xy));
    float4       result    = lerp(processed, tex2Dfetch(Original, int2(vpos.xy)), mask);
    if (hudShow)
        result.rgb = lerp(result.rgb, float3(0.9, 0.1, 0.1) * max(Luma(abs(result.rgb)), 0.35), mask * 0.7);
#if VKPOST_HUD_ALPHA
    result.a = 1.0 - mask;
#else
    result.a = processed.a;
#endif
    return result;
}

technique vkPostHud
{
    pass Edges { VertexShader = PostProcessVS; PixelShader = PS_Edges; RenderTarget = EdgesTex; }
    pass Moved { VertexShader = PostProcessVS; PixelShader = PS_Moved; RenderTarget = MovedTex; }
    pass State { VertexShader = PostProcessVS; PixelShader = PS_State; RenderTarget = StateTex; }
    pass HudEdges { VertexShader = PostProcessVS; PixelShader = PS_HudEdges; RenderTarget = HudEdgesTex; }
    pass StoreState { VertexShader = PostProcessVS; PixelShader = PS_StoreState; RenderTarget = LastStateTex; }
    pass Blocks { VertexShader = PostProcessVS; PixelShader = PS_Blocks; RenderTarget = BlocksTex; }
    pass Grow { VertexShader = PostProcessVS; PixelShader = PS_Grow; RenderTarget = GrownTex; }
    pass Shrink { VertexShader = PostProcessVS; PixelShader = PS_Shrink; RenderTarget = ClosedTex; }
    pass Mask { VertexShader = PostProcessVS; PixelShader = PS_Mask; RenderTarget = MaskTex; }
    pass StoreMask { VertexShader = PostProcessVS; PixelShader = PS_StoreMask; RenderTarget = LastMaskTex; }
    pass Hud { VertexShader = PostProcessVS; PixelShader = PS_Hud; }
}
