#version 450
#extension GL_EXT_scalar_block_layout : require
#extension GL_GOOGLE_include_directive : require
#define PBR_CONTACT_SHADOWS
#define PBR_GI_SOURCE
#include "deferred_lighting.glsl"
