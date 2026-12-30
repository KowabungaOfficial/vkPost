// More mip levels than the texture's size has: the smallest one is the picture's average.
#include "Common.fxh"

texture Small { Width = 64; Height = 64; Format = RGBA8; MipLevels = 12; };
sampler SmallSampler { Texture = Small; };

float4 CopyPS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return tex2D(BackBuffer, texcoord); }
float4 AveragePS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target { return tex2Dlod(SmallSampler, float4(0.5, 0.5, 0.0, 11.0)); }

technique ManyMips
{
    pass { VertexShader = FullScreenVS; PixelShader = CopyPS; RenderTarget = Small; }
    pass { VertexShader = FullScreenVS; PixelShader = AveragePS; }
}
