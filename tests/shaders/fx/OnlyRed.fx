// A pass that writes only the red channel: green and blue stay the picture's.
#include "Common.fxh"

float4 PS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return 0.5; }

technique OnlyRed { pass { VertexShader = FullScreenVS; PixelShader = PS; RenderTargetWriteMask = 1; } }
