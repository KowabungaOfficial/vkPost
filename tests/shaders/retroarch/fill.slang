#version 450
// vkPost's tests: fills the screen with the color its parameters say, or with the color of the preset's texture TestLut

layout(push_constant) uniform Push
{
    vec4 SourceSize;
    vec4 OutputSize;
    uint FrameCount;
    float FILL_RED;
    float FILL_GREEN;
    float FILL_BLUE;
    float FILL_FROM_LUT;
} params;

#pragma parameter FILL_RED "Red" 0.5 0.0 1.0 0.05
#pragma parameter FILL_GREEN "Green" 0.5 0.0 1.0 0.05
#pragma parameter FILL_BLUE "Blue" 0.5 0.0 1.0 0.05
#pragma parameter FILL_FROM_LUT "The color of the texture" 0.0 0.0 1.0 1.0

layout(std140, set = 0, binding = 0) uniform UBO
{
    mat4 MVP;
} global;

#pragma stage vertex
layout(location = 0) in vec4 Position;
layout(location = 1) in vec2 TexCoord;
layout(location = 0) out vec2 vTexCoord;

void main()
{
    gl_Position = global.MVP * Position;
    vTexCoord = TexCoord;
}

#pragma stage fragment
layout(location = 0) in vec2 vTexCoord;
layout(location = 0) out vec4 FragColor;
layout(set = 0, binding = 2) uniform sampler2D Source;
layout(set = 0, binding = 3) uniform sampler2D TestLut;

void main()
{
    vec3 color = params.FILL_FROM_LUT > 0.5 ? texture(TestLut, vec2(0.5)).rgb : vec3(params.FILL_RED, params.FILL_GREEN, params.FILL_BLUE);
    // Source is read so it stays bound, as in a real shader; it changes nothing
    FragColor = vec4(color + 0.0 * texture(Source, vTexCoord).rgb, 1.0);
}
