// a hidden technique that is on by default and runs once (timeout) clears a counter, the main technique counts frames
void VS(uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord = float2((id == 2) ? 2.0 : 0.0, (id == 1) ? 2.0 : 0.0);
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
texture1D CounterTex { Width = 1; Format = R32F; };
sampler1D sCounter { Texture = CounterTex; };
storage1D stCounter { Texture = CounterTex; };
void ClearCS(uint3 id : SV_DispatchThreadID) { tex1Dstore(stCounter, 0, 0.0); }
void CountCS(uint3 id : SV_DispatchThreadID) { tex1Dstore(stCounter, 0, min(tex1Dfetch(stCounter, 0).x + 0.1, 1.0)); }
float4 ShowPS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return float4(0.0, tex1Dfetch(sCounter, 0).x, 0.0, 1.0); }
technique Setup < hidden = true; enabled = true; timeout = 1; >
{
    pass { ComputeShader = ClearCS<1, 1>; DispatchSizeX = 1; DispatchSizeY = 1; }
}
technique Count
{
    pass { ComputeShader = CountCS<1, 1>; DispatchSizeX = 1; DispatchSizeY = 1; }
    pass { VertexShader = VS; PixelShader = ShowPS; }
}
