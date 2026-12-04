#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define REFLECTION_TEXTURES 8
#define REFLECTION_3BE1_RASTER
#define REFLECTION_CENTROID_COLOR
#include "scene_reflection_material.glsl"
