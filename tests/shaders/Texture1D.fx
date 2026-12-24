// test shader of 1D textures (OpenGL ES has none, vkPost makes them 2D textures one texel high there): a compute shader
// fills a ramp and counts with image atomics, a pixel shader checks every way of reading them. Green if all of them
// work; the red channel says which check failed first (0.1 for the first, 0.2 for the second and so on).
void VS(uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord = float2((id == 2) ? 2.0 : 0.0, (id == 1) ? 2.0 : 0.0);
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// texel i holds i / 4 in red
texture1D RampTex { Width = 4; Format = RGBA16F; };
sampler1D sRamp { Texture = RampTex; MagFilter = POINT; MinFilter = POINT; MipFilter = POINT; };
sampler1D sRampLinear { Texture = RampTex; MagFilter = LINEAR; MinFilter = LINEAR; };
storage1D stRamp { Texture = RampTex; };

// texel 0 holds the storage's size (2), texel 1 counts the threads of the dispatch
texture1D CountTex { Width = 2; Format = R32U; };
sampler1D<uint> sCount { Texture = CountTex; };
storage1D<uint> stCount { Texture = CountTex; };

void ClearCS(uint3 id : SV_DispatchThreadID)
{
    tex1Dstore(stCount, 0, 0u);
    tex1Dstore(stCount, 1, 0u);
}

void FillCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x < 4 && id.y == 0)
        tex1Dstore(stRamp, int(id.x), float4(id.x / 4.0, 0.0, 0.0, 1.0));
    atomicAdd(stCount, 1, 1u);
    if (all(id == 0))
        tex1Dstore(stCount, 0, uint(tex1Dsize(stCount)));
}

float4 CheckPS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    if (tex1Dsize(sRamp) != 4)
        return float4(0.1, 0.0, 0.0, 1.0);
    if (abs(tex1Dfetch(sRamp, 2).r - 0.5) > 0.01)
        return float4(0.2, 0.0, 0.0, 1.0);
    if (abs(tex1D(sRamp, 2.5 / 4.0).r - 0.5) > 0.01)
        return float4(0.3, 0.0, 0.0, 1.0);
    if (abs(tex1D(sRamp, 1.5 / 4.0, 1).r - 0.5) > 0.01)
        return float4(0.4, 0.0, 0.0, 1.0);
    if (abs(tex1Dlod(sRamp, float4(3.5 / 4.0, 0.0, 0.0, 0.0)).r - 0.75) > 0.01)
        return float4(0.5, 0.0, 0.0, 1.0);
    if (abs(tex1Dgrad(sRamp, 0.5 / 4.0, 0.0, 0.0).r) > 0.01)
        return float4(0.6, 0.0, 0.0, 1.0);
    if (abs(tex1D(sRampLinear, 2.0 / 4.0).r - 0.375) > 0.02)
        return float4(0.7, 0.0, 0.0, 1.0);
    if (tex1Dfetch(sCount, 1) != 64u)
        return float4(0.8, 0.0, 0.0, 1.0);
    if (tex1Dfetch(sCount, 0) != 2u || tex1Dsize(sCount) != 2)
        return float4(0.9, 0.0, 0.0, 1.0);
    return float4(0.0, 1.0, 0.0, 1.0);
}

technique OneDimensional
{
    pass { ComputeShader = ClearCS<1, 1>; DispatchSizeX = 1; DispatchSizeY = 1; }
    pass { ComputeShader = FillCS<8, 8>; DispatchSizeX = 1; DispatchSizeY = 1; }
    pass { VertexShader = VS; PixelShader = CheckPS; }
}
