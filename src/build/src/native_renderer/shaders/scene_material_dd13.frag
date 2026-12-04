#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0;layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1;layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2;layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t3;layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=8) uniform texture2D t4;layout(set=0,binding=9) uniform sampler s4;
layout(set=0,binding=10) uniform texture2D t5;layout(set=0,binding=11) uniform sampler s5;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants{uvec4 bits[];} constants;
layout(location=0) in vec4 r0;layout(location=1) in vec4 r1;layout(location=2) in vec4 r2;
layout(location=3) in vec4 r3;layout(location=4) in vec4 normal;layout(location=8) in vec4 color;
layout(location=0) out vec4 output_color;
layout(push_constant) uniform MaterialRaster {
 vec4 c0;vec4 c1;vec4 c3;vec4 c4;vec4 c142;
 uint alpha_enabled;uint alpha_compare;float alpha_reference;
} raster;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
#include "scene_diffuse_lighting.glsl"
void main() {
    vec4 base=texture(sampler2D(t0,s0),r0.zw)*c(0);
    float base_mask=texture(sampler2D(t1,s1),r1.xy).r;
    vec4 overlay=texture(sampler2D(t2,s2),r1.zw)*c(1);
    float overlay_mask=texture(sampler2D(t3,s3),r2.xy).r;
    vec3 additive=texture(sampler2D(t4,s4),r2.zw).rgb;
    vec3 directional_mask=max(texture(sampler2D(t5,s5),r3.xy).rgb,vec3(c(255).z));
    vec3 light=scene_diffuse_lighting(normal.xyz,directional_mask)+additive;
    vec3 base_color=base.rgb*light*color.rgb;
    vec3 overlay_color=overlay.rgb*light*color.rgb;
    float overlay_weight=overlay.a*overlay_mask*color.a;
    if(raster.alpha_enabled!=0u && !(base.a*base_mask*color.a>raster.alpha_reference))discard;
    output_color=vec4(mix(base_color,overlay_color,overlay_weight),base.a*base_mask*color.a);
}
