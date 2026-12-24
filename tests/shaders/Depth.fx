// shows the depth buffer (depthCapture = on) as gray: the raw depth value, not linearized
texture DepthTex : DEPTH;
sampler sDepth { Texture = DepthTex; };
void VS(uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord = float2((id == 2) ? 2.0 : 0.0, (id == 1) ? 2.0 : 0.0);
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
float4 PS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target
{
    const float depth = tex2D(sDepth, uv).r;
    return float4(depth, depth, depth, 1.0);
}
technique Depth { pass { VertexShader = VS; PixelShader = PS; } }
