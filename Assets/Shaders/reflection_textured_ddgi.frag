#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define DDGI_PROBE_SET 2
#define REFLECTION_QUALITY
#extension GL_EXT_nonuniform_qualifier : require
#define REFLECTION_TEXTURES
#include "reflection_trace.glsl"

