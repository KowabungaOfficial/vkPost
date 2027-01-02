#version 450
// for tests/vulkan_texture_test.cpp: a texture over the whole picture, push constants say how large a part of it
layout(push_constant) uniform Constants
{
    vec2 part;
};
layout(location = 0) out vec2 coordinates;
void main()
{
    vec2 corner = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    coordinates = corner * part;
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
