#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D t0;layout(set=0,binding=1) uniform sampler s0;
layout(set=0,binding=2) uniform texture2D t1;layout(set=0,binding=3) uniform sampler s1;
layout(set=0,binding=4) uniform texture2D t2;layout(set=0,binding=5) uniform sampler s2;
layout(set=0,binding=6) uniform texture2D t3;layout(set=0,binding=7) uniform sampler s3;
layout(set=0,binding=8) uniform texture2D t4;layout(set=0,binding=9) uniform sampler s4;
layout(set=0,binding=10) uniform texture2D t5;layout(set=0,binding=11) uniform sampler s5;
layout(set=0,binding=20,std430) readonly buffer MaterialPixelConstants { uvec4 bits[]; } constants;
layout(location=0) in vec4 uv0;layout(location=1) in vec4 uv1;
layout(location=2) in vec4 uv23;layout(location=3) in vec4 surface_normal;
layout(location=4) in vec4 world_position;layout(location=7) in vec4 vertex_color;
layout(location=0) out vec4 output_color;
vec4 c(uint i){return uintBitsToFloat(constants.bits[i]);}
#include "scene_diffuse_lighting.glsl"
vec3 normalize_source(vec3 value){
 float length_squared=dot(value,value);
 return length_squared==0.0?vec3(0.0):value*inversesqrt(abs(length_squared));
}
void main(){
 vec4 base=texture(sampler2D(t0,s0),uv0.xy*c(2).x)*c(1);
 vec3 directional_detail=texture(sampler2D(t1,s1),uv0.xy*c(2).z).rgb;
 vec3 blended_detail=texture(sampler2D(t2,s2),uv1.zw*c(5).x).rgb*c(4).rgb;
 float view_scale=texture(sampler2D(t3,s3),uv1.zw*c(5).y).r;
 vec3 diffuse=texture(sampler2D(t4,s4),uv23.xy).rgb;
 vec3 mask=max(texture(sampler2D(t5,s5),uv23.zw).rgb,vec3(c(255).z));
 vec3 normal=surface_normal.xyz;
 vec3 lighting=(scene_diffuse_lighting(normal,mask)+diffuse)*vertex_color.rgb;
 vec3 view=normalize_source(c(243).xyz-world_position.xyz)*view_scale;
 vec3 half_direction=normalize_source(view-c(177).xyz);
 float cosine=clamp(dot(normal,half_direction),0.0,1.0);
 float highlight=dot(normal,-c(177).xyz)>0.0?
     (c(0).x==0.0?1.0:exp2(c(0).x*log2(cosine))):0.0;
 vec3 specular=highlight*c(178).rgb*mask*directional_detail*c(3).rgb;
 vec3 primary=lighting*base.rgb+specular;
 // The source blends a second scaled-detail result with a normal-dependent
 // weight. This branch remains a candidate until a same-frame pixel probe.
 float weight=clamp(normal.z*normal.z-normal.y*normal.y,0.0,1.0);
 output_color=vec4(mix(primary,lighting*blended_detail,weight),base.a);
}
