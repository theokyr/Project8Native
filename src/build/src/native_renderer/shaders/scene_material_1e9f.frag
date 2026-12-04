#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D texture0; layout(set=0,binding=1) uniform sampler sampler0;
layout(set=0,binding=2) uniform texture2D texture1; layout(set=0,binding=3) uniform sampler sampler1;
layout(set=0,binding=4) uniform texture2D texture2; layout(set=0,binding=5) uniform sampler sampler2;
layout(set=0,binding=6) uniform texture2D texture3; layout(set=0,binding=7) uniform sampler sampler3;
layout(set=0,binding=8) uniform texture2D texture4; layout(set=0,binding=9) uniform sampler sampler4;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants {uvec4 bits[];} constants;
layout(location=0) in vec4 i0; layout(location=1) in vec4 i1; layout(location=2) in vec4 i2;
layout(location=3) in vec4 i3; layout(location=4) in vec4 i4; layout(location=8) in vec4 i8;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
#include "scene_diffuse_lighting.glsl"
void main() {
    vec4 base = texture(sampler2D(texture0, sampler0), i0.xy) * c(0);
    vec4 layer = texture(sampler2D(texture1, sampler1), i0.zw) * c(1);
    float layer_mask = texture(sampler2D(texture2, sampler2), i1.xy).r;
    vec3 additive = texture(sampler2D(texture3, sampler3), i2.zw).rgb;
    vec3 mask = texture(sampler2D(texture4, sampler4), i3.xy).rgb;
    float weight = layer.a * layer_mask * i8.a;
    vec3 surface = base.rgb + weight * (layer.rgb - base.rgb);
    vec3 light = scene_diffuse_lighting(i4.xyz, mask) + additive;
    output_color = vec4(surface * i8.rgb * light, base.a);
}
