#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0; layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1; layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2; layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants {uvec4 bits[];} constants;
layout(location=0) in vec4 r0; layout(location=1) in vec4 r1; layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3; layout(location=4) in vec4 r4; layout(location=5) in vec4 r5;
layout(location=6) in vec4 r6; layout(location=7) in vec4 r7; layout(location=8) in vec4 r8;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform MaterialRaster {
 vec4 c0;vec4 c1;vec4 c3;vec4 c4;vec4 c142;
 uint alpha_enabled;uint alpha_compare;float alpha_reference;
} raster;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
#include "scene_diffuse_lighting.glsl"
void main() {
    vec4 base = texture(sampler2D(texture0, sampler0), r0.xy) * c(0);
    vec3 additive = texture(sampler2D(texture1, sampler1), r2.zw).rgb;
    vec3 mask = texture(sampler2D(texture2, sampler2), r3.xy).rgb;
    vec3 light = scene_diffuse_lighting(r4.xyz, mask) + additive;
    if(raster.alpha_enabled!=0u && !(base.a>raster.alpha_reference))discard;
    output_color = vec4(base.rgb * r8.rgb * light, base.a);
}
