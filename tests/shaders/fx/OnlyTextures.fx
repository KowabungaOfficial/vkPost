// A technique that never writes the back buffer (it prepares a texture for others): the picture goes on as it is.
#include "Common.fxh"

texture Prepared { Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = RGBA8; };

float4 PS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return 1.0 - tex2D(BackBuffer, texcoord); }

technique OnlyTextures { pass { VertexShader = FullScreenVS; PixelShader = PS; RenderTarget = Prepared; } }
