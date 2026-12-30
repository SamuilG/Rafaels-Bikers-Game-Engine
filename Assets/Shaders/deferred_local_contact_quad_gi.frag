#version 460
#extension GL_EXT_scalar_block_layout : require
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_KHR_shader_subgroup_basic : require
#extension GL_KHR_shader_subgroup_ballot : require
#extension GL_KHR_shader_subgroup_shuffle : require
#define PBR_LOCAL_QUADS
#define PBR_LOCAL_VISIBILITY
#define PBR_CONTACT_SHADOWS
#define PBR_GI_SOURCE
#include "deferred_lighting.glsl"
