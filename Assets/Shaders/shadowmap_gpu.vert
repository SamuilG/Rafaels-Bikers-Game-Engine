#version 450

layout(location = 0) in vec3 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in mat4 model;
layout(location = 0) out vec2 v2fTexCoord;
layout(push_constant) uniform Projection { mat4 lightVP; };

void main()
{
    v2fTexCoord = uv;
    gl_Position = (lightVP * model) * vec4(position, 1.0);
}
