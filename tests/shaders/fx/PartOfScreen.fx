// Two passes of which each draws a rectangle: the rest of the picture stays, and the first one's rectangle too.
#include "Common.fxh"

float4 Corner(uint id, float2 from, float2 to)
{
    const float2 at = float2((id == 1 || id == 2 || id == 4) ? to.x : from.x, (id == 2 || id == 4 || id == 5) ? to.y : from.y);
    return float4(at * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

void LeftVS(in uint id : SV_VertexID, out float4 position : SV_Position) { position = Corner(id, float2(0.0, 0.0), float2(0.25, 0.5)); }
void RightVS(in uint id : SV_VertexID, out float4 position : SV_Position) { position = Corner(id, float2(0.75, 0.0), float2(1.0, 0.5)); }
float4 RedPS(float4 position : SV_Position) : SV_Target { return float4(1.0, 0.0, 0.0, 1.0); }
float4 GreenPS(float4 position : SV_Position) : SV_Target { return float4(0.0, 1.0, 0.0, 1.0); }

technique PartOfScreen
{
    pass { VertexShader = LeftVS; PixelShader = RedPS; VertexCount = 6; }
    pass { VertexShader = RightVS; PixelShader = GreenPS; VertexCount = 6; }
}
