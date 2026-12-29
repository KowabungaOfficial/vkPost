// Keeps its own result for the next frame, read from the back buffer after it was written: 1/16 brighter every frame, up to
// 0.5. PASSES: how many times the back buffer is written.
#include "Common.fxh"

#ifndef PASSES
#define PASSES 1
#endif

texture Kept { Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = RGBA8; };
sampler KeptSampler { Texture = Kept; MinFilter = POINT; MagFilter = POINT; };

float4 SamePS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return tex2D(BackBuffer, texcoord); }
float4 BrighterPS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target
{
    return float4(min(tex2D(KeptSampler, texcoord).rgb + 0.0625, 0.5), 1.0);
}

technique KeepsResult
{
#if PASSES > 1
    pass { VertexShader = FullScreenVS; PixelShader = SamePS; }
#endif
#if PASSES > 2
    pass { VertexShader = FullScreenVS; PixelShader = SamePS; }
#endif
    pass { VertexShader = FullScreenVS; PixelShader = BrighterPS; }
    pass { VertexShader = FullScreenVS; PixelShader = SamePS; RenderTarget = Kept; }
}
