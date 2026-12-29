// Without a depth buffer the DEPTH texture is 0, and bufready_depth says that there is none: blue. Red is the texture.
#include "Common.fxh"

uniform bool HasDepth < source = "bufready_depth"; >;

texture DepthTex : DEPTH;
sampler Depth { Texture = DepthTex; };

float4 PS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target
{
    return float4(tex2D(Depth, texcoord).x, 0.0, HasDepth ? 0.0 : 1.0, 1.0);
}

technique NoDepth { pass { VertexShader = FullScreenVS; PixelShader = PS; } }
