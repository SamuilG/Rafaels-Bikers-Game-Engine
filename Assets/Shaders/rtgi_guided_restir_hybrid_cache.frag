#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define RTGI_GUIDED
#define RTGI_RESTIR
#define RTGI_HYBRID
#define RTGI_CACHE
#include "rtgi_trace.glsl"
