// test shaders of ReShade features: compute shaders, storage objects, 1D and 3D textures, passes that keep pixels

// compute shader tests: each technique shows one color if its feature works
void VS(uint id : SV_VertexID, out float4 position : SV_Position, out float2 texcoord : TEXCOORD)
{
    texcoord = float2((id == 2) ? 2.0 : 0.0, (id == 1) ? 2.0 : 0.0);
    position = float4(texcoord * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// Store: a compute shader fills a texture with blue, a pixel shader shows it
texture2D StoreTex { Width = 64; Height = 64; Format = RGBA8; };
sampler2D sStore { Texture = StoreTex; };
storage2D stStore { Texture = StoreTex; };
void StoreCS(uint3 id : SV_DispatchThreadID) { tex2Dstore(stStore, id.xy, float4(0.0, 0.0, 1.0, 1.0)); }
float4 StorePS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return tex2D(sStore, uv); }
technique Store
{
    pass { ComputeShader = StoreCS<8, 8>; DispatchSizeX = 8; DispatchSizeY = 8; }
    pass { VertexShader = VS; PixelShader = StorePS; }
}

// Invert: a pixel shader renders red, a compute shader inverts it into another texture (cyan), a pixel shader shows it
texture2D RedTex { Width = 32; Height = 32; Format = RGBA16F; };
sampler2D sRed { Texture = RedTex; };
texture2D InvTex { Width = 32; Height = 32; Format = RGBA16F; };
sampler2D sInv { Texture = InvTex; };
storage2D stInv { Texture = InvTex; };
float4 RedPS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return float4(1.0, 0.0, 0.0, 1.0); }
void InvertCS(uint3 id : SV_DispatchThreadID)
{
    float4 c = tex2Dfetch(sRed, int2(id.xy));
    tex2Dstore(stInv, id.xy, float4(1.0 - c.rgb, 1.0));
}
float4 InvPS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return tex2D(sInv, uv); }
technique Invert
{
    pass { VertexShader = VS; PixelShader = RedPS; RenderTarget = RedTex; }
    pass { ComputeShader = InvertCS<8, 8>; DispatchSizeX = 4; DispatchSizeY = 4; }
    pass { VertexShader = VS; PixelShader = InvPS; }
}

// Volume: a compute shader fills a 3D texture with green, a pixel shader samples its middle slice
texture3D VolTex { Width = 8; Height = 8; Depth = 8; Format = RGBA8; };
sampler3D sVol { Texture = VolTex; };
storage3D stVol { Texture = VolTex; };
void VolumeCS(uint3 id : SV_DispatchThreadID) { tex3Dstore(stVol, id, float4(0.0, 1.0, 0.0, 1.0)); }
float4 VolumePS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return tex3D(sVol, float3(uv, 0.5)); }
technique Volume
{
    pass { ComputeShader = VolumeCS<4, 4, 4>; DispatchSizeX = 2; DispatchSizeY = 2; DispatchSizeZ = 2; }
    pass { VertexShader = VS; PixelShader = VolumePS; }
}

// Shared: 64 threads count themselves in group shared memory; the first one writes the count (yellow if 64)
texture2D CountTex { Width = 1; Height = 1; Format = RGBA8; };
sampler2D sCount { Texture = CountTex; };
storage2D stCount { Texture = CountTex; };
groupshared uint counter;
void SharedCS(uint3 tid : SV_GroupThreadID)
{
    if (all(tid == 0))
        counter = 0;
    barrier();
    atomicAdd(counter, 1u);
    barrier();
    if (all(tid == 0))
        tex2Dstore(stCount, int2(0, 0), float4(counter / 64.0, counter / 64.0, 0.0, 1.0));
}
float4 SharedPS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return tex2Dfetch(sCount, int2(0, 0)); }
technique Shared
{
    pass { ComputeShader = SharedCS<8, 8>; DispatchSizeX = 1; DispatchSizeY = 1; }
    pass { VertexShader = VS; PixelShader = SharedPS; }
}

// Level: a compute shader writes magenta to mip level 1 only, a pixel shader reads that level
texture2D LevelTex { Width = 16; Height = 16; MipLevels = 2; Format = RGBA8; };
sampler2D sLevel { Texture = LevelTex; };
storage2D stLevel { Texture = LevelTex; MipLevel = 1; };
void LevelCS(uint3 id : SV_DispatchThreadID) { tex2Dstore(stLevel, id.xy, float4(1.0, 0.0, 1.0, 1.0)); }
float4 LevelPS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return tex2Dlod(sLevel, float4(uv, 0.0, 1.0)); }
technique Level
{
    pass { ComputeShader = LevelCS<8, 8>; DispatchSizeX = 1; DispatchSizeY = 1; }
    pass { VertexShader = VS; PixelShader = LevelPS; }
}

// Back: a pixel shader writes red to the back buffer, a compute shader inverts the back buffer into a texture (cyan)
texture BackBufferTex : COLOR;
sampler BackBuffer { Texture = BackBufferTex; };
texture2D ScreenTex { Width = BUFFER_WIDTH; Height = BUFFER_HEIGHT; Format = RGBA8; };
sampler2D sScreen { Texture = ScreenTex; };
storage2D stScreen { Texture = ScreenTex; };
void BackCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x < BUFFER_WIDTH && id.y < BUFFER_HEIGHT)
        tex2Dstore(stScreen, id.xy, float4(1.0 - tex2Dfetch(BackBuffer, int2(id.xy)).rgb, 1.0));
}
float4 ScreenPS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return tex2D(sScreen, uv); }
technique Back
{
    pass { VertexShader = VS; PixelShader = RedPS; }
    pass { ComputeShader = BackCS<8, 8>; DispatchSizeX = (BUFFER_WIDTH + 7) / 8; DispatchSizeY = (BUFFER_HEIGHT + 7) / 8; }
    pass { VertexShader = VS; PixelShader = ScreenPS; }
}

// Uniform: a compute shader stores a uniform from the config once frames are counted (magenta by default)
uniform float3 FillColor < ui_type = "color"; > = float3(1.0, 0.0, 1.0);
uniform uint Frames < source = "framecount"; >;
void UniformCS(uint3 id : SV_DispatchThreadID) { tex2Dstore(stStore, id.xy, Frames > 0 ? float4(FillColor, 1.0) : float4(0.0, 0.0, 0.0, 1.0)); }
technique Uniform
{
    pass { ComputeShader = UniformCS<8, 8>; DispatchSizeX = 8; DispatchSizeY = 8; }
    pass { VertexShader = VS; PixelShader = StorePS; }
}

// Mips: a compute shader writes level 0, the pass generates the mip maps, a pixel shader reads level 2 (green)
texture2D MipTex { Width = 32; Height = 32; MipLevels = 3; Format = RGBA8; };
sampler2D sMip { Texture = MipTex; };
storage2D stMip { Texture = MipTex; };
void MipsCS(uint3 id : SV_DispatchThreadID) { tex2Dstore(stMip, id.xy, float4(0.0, 1.0, 0.0, 1.0)); }
float4 MipsPS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return tex2Dlod(sMip, float4(uv, 0.0, 2.0)); }
technique Mips
{
    pass { ComputeShader = MipsCS<8, 8>; DispatchSizeX = 4; DispatchSizeY = 4; GenerateMipMaps = true; }
    pass { VertexShader = VS; PixelShader = MipsPS; }
}

// Narrow: a storage texture in a format that needs shaderStorageImageExtendedFormats in Vulkan (R8), red if written
texture2D NarrowTex { Width = 8; Height = 8; Format = R8; };
sampler2D sNarrow { Texture = NarrowTex; };
storage2D<float> stNarrow { Texture = NarrowTex; };
void NarrowCS(uint3 id : SV_DispatchThreadID) { tex2Dstore(stNarrow, id.xy, 1.0); }
float4 NarrowPS(float4 p : SV_Position, float2 uv : TEXCOORD) : SV_Target { return float4(tex2D(sNarrow, uv).r, 0.0, 0.0, 1.0); }
technique Narrow
{
    pass { ComputeShader = NarrowCS<8, 8>; DispatchSizeX = 1; DispatchSizeY = 1; }
    pass { VertexShader = VS; PixelShader = NarrowPS; }
}

// SignedId: the dispatch thread ID declared as int3 (GLSL's gl_GlobalInvocationID is a uvec3), blue if stored
void SignedIdCS(int3 id : SV_DispatchThreadID) { tex2Dstore(stStore, id.xy, float4(0.0, 0.0, 1.0, 1.0)); }
technique SignedId
{
    pass { ComputeShader = SignedIdCS<8, 8>; DispatchSizeX = 8; DispatchSizeY = 8; }
    pass { VertexShader = VS; PixelShader = StorePS; }
}
