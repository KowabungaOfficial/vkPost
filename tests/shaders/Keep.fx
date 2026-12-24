// passes that write the back buffer but keep some of its pixels, as ReShade renders into the back buffer itself
void VS(uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord = float2((id == 2) ? 2.0 : 0.0, (id == 1) ? 2.0 : 0.0);
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
float4 GreenPS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return float4(0.0, 1.0, 0.0, 1.0); }
float4 HalfRedPS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    if (uv.x < 0.5)
        discard;
    return float4(1.0, 0.0, 0.0, 1.0);
}
float4 RedPS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return float4(1.0, 0.0, 0.0, 1.0); }
void OffscreenVS(out float4 position : SV_Position) { position = -2.0; }
void NothingPS() { discard; }
// left half green, right half red
technique Discard
{
    pass { VertexShader = VS; PixelShader = GreenPS; }
    pass { VertexShader = VS; PixelShader = HalfRedPS; }
}
// green + red = yellow
technique Blend
{
    pass { VertexShader = VS; PixelShader = GreenPS; }
    pass { VertexShader = VS; PixelShader = RedPS; BlendEnable = true; SrcBlend = ONE; DestBlend = ONE; }
}
// three back buffer writes (the last one into the swapchain image): green, then a point that draws nothing, then half red
technique Three
{
    pass { VertexShader = VS; PixelShader = GreenPS; }
    pass { VertexShader = OffscreenVS; PixelShader = NothingPS; PrimitiveTopology = POINTLIST; VertexCount = 1; }
    pass { VertexShader = VS; PixelShader = HalfRedPS; }
}
