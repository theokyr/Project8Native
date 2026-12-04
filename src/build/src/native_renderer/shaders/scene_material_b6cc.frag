#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0;layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1;layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2;layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=20,std430) readonly buffer Constants{uvec4 bits[];} constants;
layout(location=0) in vec4 r0;layout(location=1) in vec4 r1;layout(location=2) in vec4 r2;
layout(location=5) in vec4 normal;layout(location=8) in vec4 color;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
#include "scene_diffuse_lighting.glsl"
void main(){
 vec4 base=texture(sampler2D(t0,s0),r0.zw)*c(0);
 vec3 additive=texture(sampler2D(t1,s1),r1.zw).rgb;
 vec3 mask=texture(sampler2D(t2,s2),r2.xy).rgb;
 vec3 light=scene_diffuse_lighting(normal.xyz,mask)+additive;
 output_color=vec4(base.rgb*color.rgb*light,base.a);
}
