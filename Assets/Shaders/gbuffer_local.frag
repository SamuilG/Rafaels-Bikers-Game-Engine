#version 450
#extension GL_EXT_scalar_block_layout : require
#extension GL_GOOGLE_include_directive : require
#define PBR_GBUFFER
#define PBR_LAYER_VISIBILITY
#include "pbr_fragment.glsl"
