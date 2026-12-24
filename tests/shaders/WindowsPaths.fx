// shaders written on Windows include files with backslashes and in any letter case (blue if found)
#include ".\Include\Colors.fxh"
void VS(uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord = float2((id == 2) ? 2.0 : 0.0, (id == 1) ? 2.0 : 0.0);
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
float4 PS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return WINDOWS_PATH_COLOR; }
technique WindowsPaths { pass { VertexShader = VS; PixelShader = PS; } }
