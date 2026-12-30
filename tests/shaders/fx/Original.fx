// vkPost's own texture semantic: the game's picture as it was before all effects.
#include "Common.fxh"

texture OriginalTex : VKPOST_ORIGINAL;
sampler Original { Texture = OriginalTex; MinFilter = POINT; MagFilter = POINT; };

float4 PS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return tex2D(Original, texcoord); }

technique Original { pass { VertexShader = FullScreenVS; PixelShader = PS; } }
