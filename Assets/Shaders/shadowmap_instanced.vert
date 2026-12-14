#version 450

layout(location = 0) in vec3 iPos;
layout(location = 1) in vec2 iTexCoord;
// Pre-multiplied lightVP * model, identical to the direct pass push constant.
layout(location = 2) in mat4 lightModel;
layout(location = 0) out vec2 v2fTexCoord;

void main()
{
    v2fTexCoord = iTexCoord;
    gl_Position = lightModel * vec4(iPos, 1.0);
}
