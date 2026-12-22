#version 450
layout(location = 0) out vec4 correction;
layout(set = 0, binding = 0) uniform sampler2D sceneColor;
layout(set = 0, binding = 1) uniform sampler2D reflections;
layout(set = 0, binding = 2) uniform sampler2D ssao;
layout(set = 0, binding = 3) uniform sampler2D sceneMask;
layout(push_constant) uniform Parameters { float editorBackdrop; } pc;

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec3 delta = texelFetch(reflections, pixel, 0).rgb;
    if (all(equal(delta, vec3(0.0))) || texelFetch(sceneMask, pixel, 0).a > 1.5) discard;
    vec4 direct = texelFetch(sceneColor, pixel, 0);
    if (pc.editorBackdrop > 0.5 && direct.a < 0.0001) discard;

    // SSR and the RT resolve already applied material AO and coverage. Only
    // attenuate the replacement by screen AO. The destination contains the
    // occluded base plus GI, so removing IBL must never subtract diffuse GI.
    float ao = texelFetch(ssao, pixel, 0).r;
    vec3 base = clamp(direct.rgb * ao, 0.0, 65504.0);
    correction = vec4(clamp(delta * ao, -base, vec3(65504.0) - base), 0.0);
}
